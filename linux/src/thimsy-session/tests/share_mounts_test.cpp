// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Network shares (SHARES; core/ShareMounts.h, modules/Shares.h): the slot keys, the kernel mount
// calls for SMB and NFS, thimsy-sharefs's command line and FUSE mount for WebDAV and FTP (WEBDAV,
// CU-WEBDAV), the errno classes Nano's error names come from, the mount table and network reads, the
// child's exit codes, the planner with a fake clock (settle, retry and back-off, the network's loss
// and return, sleep and wake, a config changed during an attempt, a mount kept from a session
// before, a WebDAV client that ended), and the Shares module through ModuleHost with a fake ShareIo
// and a temporary config store (the error keys it publishes, an attempt that never answers, the
// sleep steps, a WebDAV share and its client's loss).
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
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
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

}  // namespace

// ---- Names and keys ------------------------------------------------------------------------------

TEST(ShareNames, KindsAndErrorsAsNanoStoresThem) {
    EXPECT_EQ(kindFromKey("smb"), Kind::Smb);
    EXPECT_EQ(kindFromKey("cifs"), Kind::Smb);
    EXPECT_EQ(kindFromKey("nfs"), Kind::Nfs);
    EXPECT_EQ(kindFromKey("https"), Kind::Webdav);
    EXPECT_EQ(kindFromKey("ftps"), Kind::Ftp);
    EXPECT_EQ(kindFromKey(""), Kind::Unknown);
    EXPECT_EQ(kindFromKey("SMB"), Kind::Unknown);   // Nano stores lowercase
    for (Error e : {Error::Unreachable, Error::SignIn, Error::NotFound, Error::Denied, Error::Certificate,
                    Error::Tls, Error::Protocol, Error::Failed}) {
        EXPECT_NE(std::string(errorKey(e)), "");
        EXPECT_EQ(errorFromKey(errorKey(e)), e);
    }
    EXPECT_STREQ(errorKey(Error::None), "");
    EXPECT_STREQ(errorKey(Error::SignIn), "signin");
    EXPECT_STREQ(errorKey(Error::NotFound), "notfound");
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

TEST(ShareFuse, ItsMountsInTheTable) {
    const std::string mi =
        "60 22 0:50 / /mnt/shares rw - tmpfs thimsy-shares rw\n"
        "61 60 0:51 / /mnt/shares/NAS rw - cifs //nas/media rw\n"
        "62 60 0:52 / /mnt/shares/My\\040Dav rw,nosuid,nodev - fuse.thimsy-sharefs https://nas/dav rw,user_id=1000\n"
        "63 62 0:53 / /mnt/shares/My\\040Dav/inner rw - fuse.thimsy-sharefs https://x/ rw\n"
        "64 60 0:54 / /mnt/shares/Other rw - fuse.sshfs x:/ rw\n";
    EXPECT_EQ(fuseSharesInMountInfo(mi), (std::vector<std::string>{"/mnt/shares/My Dav"}));
    EXPECT_EQ(sharesInMountInfo(mi).size(), 3u);
    EXPECT_TRUE(fuseSharesInMountInfo("").empty());
}

TEST(ShareCalls, ErrnoClassesAndTheNextCall) {
    EXPECT_EQ(classifyMountErrno(Kind::Smb, EACCES), Error::SignIn);
    EXPECT_EQ(classifyMountErrno(Kind::Nfs, EACCES), Error::Denied);
    EXPECT_EQ(classifyMountErrno(Kind::Smb, EKEYEXPIRED), Error::SignIn);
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
    for (Error want : {Error::Unreachable, Error::SignIn, Error::NotFound, Error::Denied, Error::Protocol,
                       Error::Failed}) {
        resultFromExitCode(exitCodeFor(false, want), &ok, &e);
        EXPECT_FALSE(ok);
        EXPECT_EQ(e, want);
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
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS");
    EXPECT_TRUE(steps[1].what == ShareStep::Do::Mount);
    EXPECT_EQ(steps[1].mountPoint, "/mnt/shares/Media");
    // A failed attempt whose keys changed meanwhile is tried again with the new keys, uncounted.
    Config other = renamed;
    other.host = "192.168.1.11";
    p.update(other, 800);
    p.mountDone(1, false, Error::Unreachable, 900);
    EXPECT_EQ(p.error(1), Error::None);
    EXPECT_EQ(p.nextDeadline(), 900 + kSettleMs);
    // Switched off while it connects: a mount that then succeeds is taken down.
    steps = p.due(900 + kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    Config off = other;
    off.enabled = false;
    p.update(off, 1500);
    p.mountDone(1, true, Error::None, 1600);
    steps = p.due(1600);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(p.error(1), Error::None);
}

TEST(SharePlanner, AnEditOfAMountedShareWaitsForItsNextMount) {
    Planner p;
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    p.mountDone(1, true, Error::None, kSettleMs);
    Config edited = smb();
    edited.password = "new";
    p.update(edited, 2000);
    EXPECT_TRUE(p.mounted(1));
    EXPECT_TRUE(p.due(10000).empty());   // as Android's daemon: read at its next start
    // A rename is a new folder: down, and up under the new name.
    Config renamed = edited;
    renamed.name = "Media";
    p.update(renamed, 3000);
    std::vector<ShareStep> steps = p.due(3000 + kSettleMs);
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(steps[1].mountPoint, "/mnt/shares/Media");
    EXPECT_EQ(steps[1].config.password, "new");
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
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_TRUE(steps[1].what == ShareStep::Do::Mount);
    EXPECT_TRUE(steps[1].config.readOnly);
}

TEST(SharePlanner, AMountedShareEditedIntoAProblemIsNotTriedAfterAWake) {
    Planner p;
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    p.mountDone(1, true, Error::None, kSettleMs);
    Config noHost = smb();
    noHost.host.clear();
    p.update(noHost, 2000);
    EXPECT_TRUE(p.mounted(1));   // the edit waits for the next mount
    p.sleep();
    ASSERT_EQ(p.due(3000).size(), 1u);   // the unmount
    p.wake(4000);
    EXPECT_TRUE(p.due(4000).empty());
    EXPECT_EQ(p.nextDeadline(), kNever);
}

TEST(SharePlanner, MountsFromASessionBefore) {
    Planner p;
    p.update(smb(1), 0);
    Config off = nfs(2);
    off.enabled = false;
    p.update(off, 0);
    p.adopt(1, "/mnt/shares/NAS");       // still wanted there: kept
    p.adopt(2, "/mnt/shares/Exports");   // switched off: down
    p.stray("/mnt/shares/Old");          // nobody's: down
    p.adopt(0, "/mnt/shares/Gone");
    EXPECT_TRUE(p.mounted(1));
    std::vector<ShareStep> steps = p.due(0);
    ASSERT_EQ(steps.size(), 3u);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/Exports");
    EXPECT_EQ(steps[1].mountPoint, "/mnt/shares/Old");
    EXPECT_EQ(steps[2].mountPoint, "/mnt/shares/Gone");
    for (const ShareStep& s : steps) EXPECT_TRUE(s.what == ShareStep::Do::Unmount);
    EXPECT_TRUE(p.due(kSettleMs).empty());   // slot 1 is not mounted again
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
    EXPECT_EQ(io->starts.size(), 2u);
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

TEST_F(SharesModuleTest, KeepsAMountFromASessionBefore) {
    info = "22 1 179:3 / / ro - erofs /dev/root ro\n"
           "60 22 0:50 / /mnt/shares rw - tmpfs thimsy-shares rw\n"
           "61 60 0:51 / /mnt/shares/NAS rw - cifs //192.168.1.10/media rw\n"
           "62 60 0:52 / /mnt/shares/Old rw - cifs //x/y rw\n";
    enableNas();
    start();
    EXPECT_TRUE(module->planner().mounted(1));
    EXPECT_EQ(io->unmounts, (std::vector<std::string>{"/mnt/shares/Old"}));
    advance(kSettleMs);
    EXPECT_TRUE(io->starts.empty());
    EXPECT_TRUE(services.logged("kept /mnt/shares/NAS"));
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

TEST_F(SharesModuleTest, AWebdavMountFromASessionBeforeIsMountedAgain) {
    fuse = true;
    info = "60 22 0:50 / /mnt/shares rw - tmpfs thimsy-shares rw\n"
           "61 60 0:51 / /mnt/shares/Dav rw,nosuid,nodev - fuse.thimsy-sharefs https://nas:5006/dav rw\n";
    enableDav();
    start();
    EXPECT_FALSE(module->planner().mounted(3));
    EXPECT_EQ(io->unmounts, (std::vector<std::string>{"/mnt/shares/Dav"}));
    EXPECT_TRUE(services.logged("whose thimsy-sharefs a session before started"));
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    EXPECT_EQ(io->starts[0].mountPoint, "/mnt/shares/Dav");
}

TEST_F(SharesModuleTest, AnFtpShareWithoutTheClientFails) {
    setSlot(4, {{"name", "Ftp"}, {"type", "ftp"}, {"host", "nas"}, {"enabled", "1"}});
    start();
    EXPECT_TRUE(services.logged("not on this image"));
    EXPECT_EQ(errorOf(4), "failed");
    advance(60000);
    EXPECT_TRUE(io->starts.empty());
}
