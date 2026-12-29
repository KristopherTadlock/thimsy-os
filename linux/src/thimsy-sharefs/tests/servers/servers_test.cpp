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

// thimsy-sharefs's requests against real servers: Curl.cpp, DavBackend.cpp and FtpBackend.cpp over
// Apache (mod_dav) and ProFTPD, the latter once as it is and once without MLSD, for the servers that
// only know LIST. Each case starts its own server as the user who runs the test, on a free port of
// 127.0.0.1, with a config, a made-up sign-in and files in a temporary folder of its own, and stops
// it when the case ends, whatever happened.
//
// Ubuntu: apache2-bin and proftpd-core (scripts/ci_host_libraries.sh). Without them the cases are
// skipped; with THIMSY_NEED_SHARE_SERVERS=1, as on GitHub, they fail instead.
//
// What these two never answer (a proxy between, a DELETE done in part) comes from a WebDAV server of the
// test's own that says what the case wrote down for it: ScriptedDav. The two together, Apache over https,
// show what a redirect between http and https comes to (its certificate: the openssl program).

#include <arpa/inet.h>
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "Backend.h"
#include "FsCore.h"
#include "Options.h"
#include "ShareTypes.h"
#include "gtest/gtest.h"

using namespace thimsysharefs;
namespace fs = std::filesystem;

namespace {

enum class Kind {
    Dav,
    DavTls,    // over https, with a self-signed certificate; /to/<port>/ leads to http on that port
    Ftp,       // MLSD listings
    OldFtp,    // refuses MLSD: LIST listings
};

constexpr char kApache[] = "/usr/sbin/apache2";
constexpr char kApacheModules[] = "/usr/lib/apache2/modules";
constexpr char kProftpd[] = "/usr/sbin/proftpd";

// Made up for this test. The two hashes are of kPassword: SHA-1 for Apache, crypt's SHA-512 for ProFTPD.
constexpr char kUser[] = "player";
constexpr char kPassword[] = "s3cret w#rd%";
constexpr char kApacheHash[] = "{SHA}BGdJwqVpZJNYOoEQOqxmNkPINx4=";
constexpr char kCryptHash[] =
    "$6$thimsytest$04PJBcpc5nClcUGOMjLcPDK6ngeksblQrOjjbrQ/IXphO0eAnfIabzTA10r7hEdXxsfWoqDLYUeT63pJvA0711";

constexpr time_t kOldTime = 1577934245;   // 2020-01-02 03:04:05 UTC
constexpr time_t kOldDay = 1577923200;    // its midnight: LIST gives an old file's date alone

struct CurlLibrary {
    CurlLibrary() {
        signal(SIGPIPE, SIG_IGN);
        setenv("no_proxy", "*", 1);
        curl_global_init(CURL_GLOBAL_DEFAULT);
    }
    ~CurlLibrary() { curl_global_cleanup(); }
};
const CurlLibrary gCurl;

void put(const std::string& path, const std::string& data) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << data;
}

std::string get(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// What a link itself is counts too: a link to nothing is there.
bool there(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

// Content in which no two parts are alike, so a wrong offset shows.
std::string content(size_t size) {
    std::string s;
    s.reserve(size);
    for (size_t i = 0; i < size; i++) s.push_back(static_cast<char>((i * 31 + i / 251) & 0xFF));
    return s;
}

int freePort() {
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 0;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof a;
    int port = 0;
    if (bind(fd, reinterpret_cast<struct sockaddr*>(&a), sizeof a) == 0 &&
        getsockname(fd, reinterpret_cast<struct sockaddr*>(&a), &len) == 0) {
        port = ntohs(a.sin_port);
    }
    close(fd);
    return port;
}

bool answers(int port) {
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(static_cast<uint16_t>(port));
    const bool ok = connect(fd, reinterpret_cast<struct sockaddr*>(&a), sizeof a) == 0;
    close(fd);
    return ok;
}

// A server of one kind and the folder it serves.
class Share {
 public:
    explicit Share(Kind kind) : kind_(kind) {}
    ~Share() {
        stop();
        if (dir_.empty()) return;
        std::error_code ignored;
        fs::remove_all(dir_, ignored);   // removes links, never what they point to
    }
    Share(const Share&) = delete;
    Share& operator=(const Share&) = delete;

    bool start(std::string* why) {
        const char* t = getenv("TMPDIR");
        std::string base = std::string(t != nullptr && *t != '\0' ? t : "/tmp") + "/thimsy-share-servers-XXXXXX";
        std::vector<char> buf(base.begin(), base.end());
        buf.push_back('\0');
        if (mkdtemp(buf.data()) == nullptr) {
            *why = std::string("no temporary folder: ") + strerror(errno);
            return false;
        }
        dir_ = fs::canonical(buf.data()).string();
        fs::create_directories(root());
        fs::create_directories(dir_ + "/spool");
        if (kind_ == Kind::DavTls && !makeCertificate()) {
            *why = "no certificate:\n" + get(dir_ + "/output.log");
            return false;
        }
        for (int attempt = 0; attempt < 3; attempt++) {   // another program may take the port first
            port_ = freePort();
            configure();
            if (launch() && up()) return true;
            stop();
        }
        *why = "the server did not start:\n" + log();
        return false;
    }

    void stop() {
        if (pid_ <= 0) return;
        kill(pid_, SIGTERM);
        for (int i = 0; i < 100; i++) {
            siginfo_t ended;
            memset(&ended, 0, sizeof ended);
            if (waitid(P_PID, static_cast<id_t>(pid_), &ended, WEXITED | WNOHANG | WNOWAIT) != 0) break;
            if (ended.si_pid == pid_) break;
            usleep(30 * 1000);
        }
        kill(-pid_, SIGKILL);   // whatever is left of it: ProFTPD has a process for each connection
        waitpid(pid_, nullptr, 0);
        pid_ = -1;
    }

    Kind kind() const { return kind_; }
    bool dav() const { return kind_ == Kind::Dav || kind_ == Kind::DavTls; }
    // The folder the share shows, which is one folder below the server's own.
    std::string root() const { return dir_ + "/served/My share"; }
    // A folder of the same user that the share does not hold.
    std::string outside() const { return dir_ + "/other disk"; }
    std::string spool() const { return dir_ + "/spool"; }

    Options options() const {
        Options o;
        o.protocol = dav() ? Protocol::Webdav : Protocol::Ftp;
        o.host = "127.0.0.1";
        o.port = port_;
        o.path = "My share";
        o.user = kUser;
        o.password = kPassword;
        o.tls = kind_ == Kind::DavTls;
        return o;
    }

    // The commands an FTP server was sent, a line each.
    std::string commands() const { return get(dir_ + "/commands.log"); }
    std::string log() const {
        std::string s = get(dir_ + "/server.log") + get(dir_ + "/output.log") + commands();
        return s.size() > 16000 ? s.substr(s.size() - 16000) : s;
    }

 private:
    // Apache: the user may do anything but this.
    static std::string allBut(const std::string& method) {
        return "<RequireAll>\nRequire valid-user\nRequire not method " + method + "\n</RequireAll>\n";
    }

    bool makeCertificate() const {
        const std::string at = "'" + dir_;
        return system(("openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=127.0.0.1 -keyout " + at +
                       "/key.pem' -out " + at + "/cert.pem' >" + at + "/output.log' 2>&1").c_str()) == 0;
    }

    void configure() {
        if (dav()) {
            put(dir_ + "/users", std::string(kUser) + ":" + kApacheHash + "\n");
            const std::string at = "127.0.0.1:" + std::to_string(port_);
            std::string c = "ServerRoot \"" + dir_ + "\"\nServerName " + at + "\nListen " + at + "\n";
            for (const char* m : {"mpm_event", "authn_core", "authn_file", "authz_core", "authz_user", "auth_basic",
                                  "dav", "dav_fs", "rewrite"}) {
                c += "LoadModule " + std::string(m) + "_module " + kApacheModules + "/mod_" + m + ".so\n";
            }
            c += "DefaultRuntimeDir \"" + dir_ + "\"\nPidFile \"" + dir_ + "/pid\"\nErrorLog \"" + dir_ +
                 "/server.log\"\nDocumentRoot \"" + dir_ + "/served\"\nDavLockDB \"" + dir_ + "/locks\"\n" +
                 "<Directory \"" + dir_ + "/served\">\n  Dav On\n  AuthType Basic\n  AuthName test\n" +
                 "  AuthUserFile \"" + dir_ + "/users\"\n  Require valid-user\n</Directory>\n" +
                 // Servers that rename nothing, that take no name of the client's own, and that let no
                 // file be written over (there only a store beside can work). One behind a proxy that
                 // gives up waiting for a MOVE.
                 "<Directory \"" + root() + "/no moves\">\n" + allBut("MOVE") + "</Directory>\n" +
                 "<Directory \"" + root() + "/no parts\">\n<FilesMatch \"\\.thimsy-part$\">\n" + allBut("PUT") +
                 "</FilesMatch>\n</Directory>\n" +
                 "<Directory \"" + root() + "/stuck\">\n<FilesMatch \"\\.thimsy-part$\">\n" + allBut("PUT DELETE") +
                 "</FilesMatch>\n</Directory>\n" +
                 "<Directory \"" + root() + "/no puts\">\n<Files \"x.sav\">\n" + allBut("PUT") +
                 "</Files>\n</Directory>\n" +
                 "<Directory \"" + root() + "/slow moves\">\nOptions FollowSymLinks\nRewriteEngine On\n" +
                 "RewriteCond %{REQUEST_METHOD} =MOVE\nRewriteRule ^ - [R=504]\n</Directory>\n";
            if (kind_ == Kind::DavTls) {
                c += "LoadModule ssl_module " + std::string(kApacheModules) + "/mod_ssl.so\nSSLEngine on\n" +
                     "SSLCertificateFile \"" + dir_ + "/cert.pem\"\nSSLCertificateKeyFile \"" + dir_ + "/key.pem\"\n" +
                     "RewriteEngine On\nRewriteRule ^/to/([0-9]+)/ http://127.0.0.1:$1/dav/ [R=307,L]\n";
            }
            put(dir_ + "/config", c);
            return;
        }
        const std::string users = dir_ + "/users";
        put(users, std::string(kUser) + ":" + kCryptHash + ":" + std::to_string(geteuid()) + ":" +
                       std::to_string(getegid()) + "::" + dir_ + "/served:/bin/sh\n");
        chmod(users.c_str(), 0600);   // ProFTPD refuses one that others can read
        const struct passwd* pw = getpwuid(geteuid());
        const std::string user = pw != nullptr ? pw->pw_name : "";
        const struct group* gr = getgrgid(getegid());
        const std::string group = gr != nullptr ? gr->gr_name : "";
        std::string c = "ServerName test\nServerType standalone\nDefaultServer on\nDefaultAddress 127.0.0.1\n"
                        "SocketBindTight on\nUseIPv6 off\nUseReverseDNS off\nPort " +
                        std::to_string(port_) + "\nUser " + user + "\nGroup " + group + "\nPidFile \"" + dir_ +
                        "/pid\"\nScoreboardFile \"" + dir_ + "/scoreboard\"\nSystemLog \"" + dir_ +
                        "/server.log\"\nTransferLog none\nExtendedLog \"" + dir_ +
                        "/commands.log\" ALL\nAuthOrder mod_auth_file.c\nAuthUserFile \"" + users +
                        "\"\nRequireValidShell off\nUseFtpUsers off\nUmask 022\nAllowOverwrite on\nShowSymlinks on\n"
                        "<IfModule mod_auth_pam.c>\n  AuthPAM off\n</IfModule>\n"
                        "<IfModule mod_delay.c>\n  DelayEngine off\n</IfModule>\n"
                        "<IfModule mod_ctrls.c>\n  ControlsEngine off\n</IfModule>\n"
                        "<IfModule mod_lang.c>\n  UseEncoding off\n</IfModule>\n"
                        // A server that does not rename onto a file that is there.
                        "<Directory \"" + root() + "/strict\">\n  AllowOverwrite off\n</Directory>\n"
                        // One that lets files be written, but neither renamed nor deleted.
                        "<Directory \"" + root() + "/keep\">\n  <Limit DELE RNFR RNTO>\n    DenyAll\n"
                        "  </Limit>\n</Directory>\n";
        if (kind_ == Kind::OldFtp) c += "<Limit MLSD>\n  DenyAll\n</Limit>\n";
        put(dir_ + "/config", c);
    }

    bool launch() {
        const std::string config = dir_ + "/config";
        // Apache: -X, one process in the foreground. ProFTPD: -n, in the foreground.
        std::vector<std::string> args = dav() ? std::vector<std::string>{kApache, "-X", "-d", dir_, "-f", config}
                                              : std::vector<std::string>{kProftpd, "-n", "-c", config};
        std::vector<char*> argv;
        for (std::string& a : args) argv.push_back(&a[0]);
        argv.push_back(nullptr);
        const int out = open((dir_ + "/output.log").c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        const int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
        const pid_t parent = getpid();
        pid_ = out >= 0 && in >= 0 ? fork() : -1;
        if (pid_ == 0) {
            setpgid(0, 0);
            prctl(PR_SET_PDEATHSIG, SIGKILL);   // it ends with the test, also when that crashes
            if (getppid() != parent) _exit(127);
            signal(SIGPIPE, SIG_DFL);
            setenv("LC_ALL", "C.UTF-8", 1);
            dup2(in, 0);
            dup2(out, 1);
            dup2(out, 2);
            execv(argv[0], argv.data());
            _exit(127);
        }
        if (out >= 0) close(out);
        if (in >= 0) close(in);
        return pid_ > 0;
    }

    bool up() {
        for (int i = 0; i < 200; i++) {
            if (waitpid(pid_, nullptr, WNOHANG) == pid_) {
                pid_ = -1;
                return false;
            }
            if (answers(port_)) return true;
            usleep(50 * 1000);
        }
        return false;
    }

    const Kind kind_;
    std::string dir_;
    int port_ = 0;
    pid_t pid_ = -1;
};

// A backend and the options it refers to.
struct Client {
    explicit Client(const Options& options)
        : o(options), b(o.protocol == Protocol::Webdav ? makeDavBackend(o) : makeFtpBackend(o)) {}
    explicit Client(const Share& s) : Client(s.options()) {}
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    Backend* operator->() { return b.get(); }

    std::string probe() {
        std::string detail;
        return errorKey(b->probe(&detail));
    }
    std::vector<Entry> list(const std::string& dir) {
        std::vector<Entry> l;
        EXPECT_EQ(b->list(dir, &l), 0) << dir;
        return l;
    }
    std::string read(const std::string& path, uint64_t off = 0, size_t len = 1 << 20) {
        std::string out;
        EXPECT_EQ(b->read(path, off, len, &out), 0) << path << " at " << off;
        return out;
    }
    int upload(const std::string& path, const std::string& data, bool keepOld = false) {
        FILE* f = tmpfile();
        if (f == nullptr) return -errno;
        const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size() && fflush(f) == 0;
        Upload u;
        u.fd = fileno(f);
        u.size = data.size();
        u.keepOld = keepOld;
        const int r = ok ? b->upload(path, u) : -EIO;
        fclose(f);
        return r;
    }

    const Options o;
    std::unique_ptr<Backend> b;
};

const Entry* find(const std::vector<Entry>& l, const std::string& name) {
    for (const Entry& e : l) {
        if (e.name == name) return &e;
    }
    return nullptr;
}

std::string whatIsMissing(Kind kind) {
    if (geteuid() == 0) return "the servers run as the test's own user, which must not be root";
    if (kind == Kind::Dav || kind == Kind::DavTls) {
        if (access(kApache, X_OK) != 0) return "no Apache (Ubuntu: apache2-bin)";
        const std::string davFs = std::string(kApacheModules) + "/mod_dav_fs.so";
        if (access(davFs.c_str(), R_OK) != 0) return "Apache has no mod_dav_fs";
        if (kind == Kind::DavTls) {
            const std::string ssl = std::string(kApacheModules) + "/mod_ssl.so";
            if (access(ssl.c_str(), R_OK) != 0) return "Apache has no mod_ssl";
            if (system("command -v openssl >/dev/null 2>&1") != 0) return "no openssl program";
        }
        return "";
    }
    if (access(kProftpd, X_OK) != 0) return "no ProFTPD (Ubuntu: proftpd-core)";
    if (getpwuid(geteuid()) == nullptr || getgrgid(getegid()) == nullptr) return "this user or its group has no name";
    return "";
}

void on(Kind kind, void (*check)(Share&)) {
    const std::string missing = whatIsMissing(kind);
    if (!missing.empty()) {
        const char* need = getenv("THIMSY_NEED_SHARE_SERVERS");
        if (need != nullptr && strcmp(need, "1") == 0) FAIL() << "THIMSY_NEED_SHARE_SERVERS=1, but " << missing;
        GTEST_SKIP() << missing;
    }
    Share share(kind);
    std::string why;
    ASSERT_TRUE(share.start(&why)) << why;
    check(share);
    if (testing::Test::HasFailure()) std::cerr << "---- the server's logs\n" << share.log() << "----\n";
}

// ---- What every server must do ------------------------------------------------------------------

void signIn(Share& s) {
    put(s.root() + "/file.txt", "x");
    EXPECT_EQ(Client(s).probe(), "");
    Options o = s.options();
    o.password = "wrong";
    EXPECT_EQ(Client(o).probe(), "signin");
    o = s.options();
    o.user.clear();
    o.password.clear();
    EXPECT_EQ(Client(o).probe(), "signin");
    o = s.options();
    o.path = "My share/none";
    EXPECT_EQ(Client(o).probe(), "notfound");
    if (!s.dav()) {
        o.path = "My share/file.txt";
        EXPECT_EQ(Client(o).probe(), "notfound");
    }
    s.stop();
    EXPECT_EQ(Client(s).probe(), "unreachable");
}

void names(Share& s) {
    const std::vector<std::string> odd = {
        "a b (USA).iso", "caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac.zip", "100% #1 + more?.txt", "x%20y.bin",
        "Tom & Jerry <3>.bin", "a; b.bin", "it's \"it\".7z",
    };
    const std::string dir = "/Caf\xc3\xa9 #1 & 100%";
    fs::create_directories(s.root() + dir + "/An + inner folder");
    for (const std::string& n : odd) {
        const std::string path = s.root() + dir + "/" + n;
        put(path, "in " + n);
        const struct timespec times[2] = {{kOldTime, 0}, {kOldTime, 0}};
        ASSERT_EQ(utimensat(AT_FDCWD, path.c_str(), times, 0), 0);
    }
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    const std::vector<Entry> top = c.list("/");
    ASSERT_EQ(top.size(), 1u);
    EXPECT_EQ("/" + top[0].name, dir);
    EXPECT_TRUE(top[0].dir);
    const std::vector<Entry> l = c.list(dir);
    EXPECT_EQ(l.size(), odd.size() + 1);
    const Entry* inner = find(l, "An + inner folder");
    ASSERT_TRUE(inner != nullptr);
    EXPECT_TRUE(inner->dir);
    EXPECT_EQ(c.list(dir + "/An + inner folder").size(), 0u);
    for (const std::string& n : odd) {
        const Entry* e = find(l, n);
        EXPECT_TRUE(e != nullptr) << n;
        if (e == nullptr) continue;
        EXPECT_FALSE(e->dir) << n;
        EXPECT_EQ(e->size, n.size() + 3) << n;
        EXPECT_EQ(e->mtime, s.kind() == Kind::OldFtp ? kOldDay : kOldTime) << n;
        EXPECT_EQ(c.read(dir + "/" + n), "in " + n);
        Entry one;
        EXPECT_EQ(c->stat(dir + "/" + n, &one), 0) << n;
        EXPECT_EQ(one.size, e->size) << n;
    }
    Entry none;
    EXPECT_EQ(c->stat(dir + "/none", &none), -ENOENT);
}

void reads(Share& s) {
    const std::string data = content(300000);
    fs::create_directories(s.root() + "/games");
    put(s.root() + "/games/rom.bin", data);
    put(s.root() + "/games/empty.bin", "");
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    EXPECT_TRUE(c.read("/games/rom.bin", 0, 1000) == data.substr(0, 1000));
    EXPECT_TRUE(c.read("/games/rom.bin", 12345, 100000) == data.substr(12345, 100000));
    EXPECT_TRUE(c.read("/games/rom.bin", 0, 300000) == data);
    EXPECT_TRUE(c.read("/games/rom.bin", 299000, 5000) == data.substr(299000));   // over the end
    EXPECT_EQ(c.read("/games/rom.bin", 300000, 10), "");                          // at the end
    EXPECT_EQ(c.read("/games/rom.bin", 400000, 10), "");                          // past it
    EXPECT_EQ(c.read("/games/empty.bin", 0, 10), "");
    std::string out;
    EXPECT_EQ(c->read("/games/none.bin", 0, 10, &out), -ENOENT);
    // The file system over it: a whole file in the pieces the kernel asks for.
    FsOptions fo;
    fo.spoolDir = s.spool();
    FsCore core(*c.b, fo, [] { return int64_t{0}; });
    uint64_t fh = 0;
    ASSERT_EQ(core.open("/games/rom.bin", O_RDONLY, &fh), 0);
    std::vector<char> buf(128 * 1024);
    std::string got;
    for (;;) {
        const int n = core.read(fh, buf.data(), buf.size(), got.size());
        ASSERT_GE(n, 0);
        if (n == 0) break;
        got.append(buf.data(), static_cast<size_t>(n));
    }
    EXPECT_TRUE(got == data);
    EXPECT_EQ(core.release(fh), 0);
}

void writes(Share& s) {
    fs::create_directories(s.root() + "/saves");
    put(s.root() + "/saves/old.sav", "a longer save than the new one");
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    EXPECT_EQ(c.upload("/saves/new #1.sav", "new"), 0);
    EXPECT_EQ(get(s.root() + "/saves/new #1.sav"), "new");
    EXPECT_EQ(c.upload("/saves/old.sav", "shorter", true), 0);
    EXPECT_EQ(get(s.root() + "/saves/old.sav"), "shorter");
    EXPECT_FALSE(there(s.root() + "/saves/.old.sav.thimsy-part"));
    EXPECT_EQ(c.upload("/saves/empty.sav", ""), 0);
    EXPECT_TRUE(there(s.root() + "/saves/empty.sav"));
    const std::string big = content(3 * 1024 * 1024 + 1);
    EXPECT_EQ(c.upload("/saves/big.sav", big), 0);
    EXPECT_TRUE(get(s.root() + "/saves/big.sav") == big);
    EXPECT_NE(c.upload("/none/x.sav", "x"), 0);
}

// Changes in a folder that was just listed: an FTP connection is still in it then, and what is named
// from the share's folder must not be looked for from there.
void changes(Share& s) {
    fs::create_directories(s.root() + "/games/games");
    put(s.root() + "/games/a.bin", "a");
    put(s.root() + "/games/games/a.bin", "another");
    put(s.root() + "/games/x.sav", "old");
    put(s.root() + "/games/x.tmp", "new");
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    c.list("/games");
    EXPECT_EQ(c->removeFile("/games/a.bin"), 0);
    EXPECT_FALSE(there(s.root() + "/games/a.bin"));
    EXPECT_EQ(get(s.root() + "/games/games/a.bin"), "another");
    c.list("/games");
    EXPECT_EQ(c->makeDir("/games/new #1"), 0);
    EXPECT_TRUE(fs::is_directory(s.root() + "/games/new #1"));
    c.list("/games/new #1");
    EXPECT_EQ(c->removeDir("/games/new #1"), 0);
    EXPECT_FALSE(there(s.root() + "/games/new #1"));
    // A save written beside the old one and renamed over it.
    c.list("/games");
    EXPECT_EQ(c->rename("/games/x.tmp", "/games/x.sav", false, true), 0);
    EXPECT_EQ(get(s.root() + "/games/x.sav"), "new");
    EXPECT_FALSE(there(s.root() + "/games/x.tmp"));
    // Nothing to rename: what is there stays.
    c.list("/games");
    EXPECT_NE(c->rename("/games/none.tmp", "/games/x.sav", false, true), 0);
    EXPECT_EQ(get(s.root() + "/games/x.sav"), "new");
    if (s.dav()) {
        EXPECT_EQ(c->rename("/games/games/a.bin", "/games/x.sav", false, false), -EEXIST);
        EXPECT_EQ(c->makeDir("/games/games"), -EEXIST);
    }
    c.list("/games");
    EXPECT_EQ(c->rename("/games/games", "/moved here", true, false), 0);
    EXPECT_EQ(get(s.root() + "/moved here/a.bin"), "another");
    // Where the server refuses to rename onto a file (configure): taken away first.
    fs::create_directories(s.root() + "/strict");
    put(s.root() + "/strict/y.sav", "old");
    put(s.root() + "/strict/y.tmp", "new");
    c.list("/strict");
    EXPECT_EQ(c->rename("/strict/y.tmp", "/strict/y.sav", false, true), 0);
    EXPECT_EQ(get(s.root() + "/strict/y.sav"), "new");
    // Stored onto a file there, with a part left from an earlier store that broke.
    put(s.root() + "/strict/.y.sav.thimsy-part", "ha");
    EXPECT_EQ(c.upload("/strict/y.sav", "newer", true), 0);
    EXPECT_EQ(get(s.root() + "/strict/y.sav"), "newer");
    EXPECT_FALSE(there(s.root() + "/strict/.y.sav.thimsy-part"));
    uint64_t total = 0;
    uint64_t available = 0;
    const int r = c->space(&total, &available);
    EXPECT_TRUE(r == 0 || r == -ENOSYS) << r;
}

// How an old save is kept until the new one is whole, on WebDAV servers that allow less than all.
void oldSaves(Share& s) {
    for (const char* dir : {"no moves", "no parts", "no puts", "stuck", "slow moves", "remote.php/dav"}) {
        fs::create_directories(s.root() + "/" + dir);
        put(s.root() + "/" + dir + "/x.sav", "old");
    }
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    // Written beside and renamed: nothing else can replace a file that must not be stored over.
    EXPECT_NE(c.upload("/no puts/x.sav", "new"), 0);
    EXPECT_EQ(get(s.root() + "/no puts/x.sav"), "old");
    EXPECT_EQ(c.upload("/no puts/x.sav", "new", true), 0);
    EXPECT_EQ(get(s.root() + "/no puts/x.sav"), "new");
    EXPECT_FALSE(there(s.root() + "/no puts/.x.sav.thimsy-part"));
    // Not renamed: stored in place, and nothing stays beside.
    EXPECT_EQ(c.upload("/no moves/x.sav", "new", true), 0);
    EXPECT_EQ(get(s.root() + "/no moves/x.sav"), "new");
    EXPECT_FALSE(there(s.root() + "/no moves/.x.sav.thimsy-part"));
    // The name beside is refused: in place, once nothing is there under it.
    put(s.root() + "/no parts/.x.sav.thimsy-part", "ha");
    EXPECT_EQ(c.upload("/no parts/x.sav", "new", true), 0);
    EXPECT_EQ(get(s.root() + "/no parts/x.sav"), "new");
    EXPECT_FALSE(there(s.root() + "/no parts/.x.sav.thimsy-part"));
    // What is there cannot be taken away, as while the server has it open: the old file stays.
    put(s.root() + "/stuck/.x.sav.thimsy-part", "ha");
    EXPECT_EQ(c.upload("/stuck/x.sav", "new", true), -EBUSY);
    EXPECT_EQ(get(s.root() + "/stuck/x.sav"), "old");
    // The MOVE may still be done: not stored over the name it gives.
    EXPECT_EQ(c.upload("/slow moves/x.sav", "new", true), -EIO);
    EXPECT_EQ(get(s.root() + "/slow moves/x.sav"), "old");
    EXPECT_EQ(get(s.root() + "/slow moves/.x.sav.thimsy-part"), "new");
    // Nextcloud's address: stored in place, so what lies beside is not touched.
    Options o = s.options();
    o.path = "My share/remote.php/dav";
    Client cloud(o);
    ASSERT_EQ(cloud.probe(), "");
    put(s.root() + "/remote.php/dav/.x.sav.thimsy-part", "ha");
    EXPECT_EQ(cloud.upload("/x.sav", "new", true), 0);
    EXPECT_EQ(get(s.root() + "/remote.php/dav/x.sav"), "new");
    EXPECT_TRUE(there(s.root() + "/remote.php/dav/.x.sav.thimsy-part"));
}

// An FTP server on which nothing is renamed or deleted: in place, from the third save on without a part.
void nothingDeleted(Share& s) {
    fs::create_directories(s.root() + "/keep");
    put(s.root() + "/keep/x.sav", "old");
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    EXPECT_EQ(c.upload("/keep/x.sav", "new", true), 0);
    EXPECT_EQ(get(s.root() + "/keep/x.sav"), "new");
    EXPECT_EQ(c.upload("/keep/x.sav", "newer", true), 0);
    EXPECT_EQ(get(s.root() + "/keep/x.sav"), "newer");
    EXPECT_EQ(c.upload("/keep/x.sav", "the newest", true), 0);
    EXPECT_EQ(get(s.root() + "/keep/x.sav"), "the newest");
    EXPECT_EQ(get(s.root() + "/keep/.x.sav.thimsy-part"), "newer");
}

// A folder goes only when the server says that nothing is in it.
void foldersGo(Share& s) {
    fs::create_directories(s.root() + "/full #1/inner");
    put(s.root() + "/full #1/inner/a.sav", "a save");
    fs::create_directories(s.root() + "/empty #1");
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    FsOptions fo;
    fo.spoolDir = s.spool();
    FsCore core(*c.b, fo, [] { return int64_t{0}; });
    EXPECT_EQ(core.rmdir("/full #1"), -ENOTEMPTY);
    EXPECT_EQ(core.rmdir("/full #1/inner"), -ENOTEMPTY);
    EXPECT_EQ(get(s.root() + "/full #1/inner/a.sav"), "a save");
    EXPECT_EQ(core.rmdir("/empty #1"), 0);
    EXPECT_FALSE(there(s.root() + "/empty #1"));
    EXPECT_EQ(core.rmdir("/none"), -ENOENT);
    if (s.dav()) {
        Entry e;
        EXPECT_EQ(c->stat("/none/a.sav", &e), -ENOENT);
    }
}

void bigFolder(Share& s) {
    constexpr int kFiles = 3000;
    fs::create_directories(s.root() + "/roms");
    for (int i = 0; i < kFiles; i++) put(s.root() + "/roms/Game " + std::to_string(i) + " (USA).zip", "");
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    const std::vector<Entry> l = c.list("/roms");
    EXPECT_EQ(l.size(), static_cast<size_t>(kFiles));
    EXPECT_TRUE(find(l, "Game 0 (USA).zip") != nullptr);
    EXPECT_TRUE(find(l, "Game 2999 (USA).zip") != nullptr);
}

// ---- Links on an FTP server ----------------------------------------------------------------------

std::vector<std::string> namesOf(const std::vector<Entry>& l) {
    std::vector<std::string> names;
    for (const Entry& e : l) names.push_back(e.name);
    std::sort(names.begin(), names.end());
    return names;
}

int timesIn(const std::string& text, const std::string& what) {
    int n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) n++;
    return n;
}

bool isLink(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode);
}

// other disk/one.sav and other disk/roms, and links to them in the share.
void makeLinks(const Share& s) {
    fs::create_directories(s.outside() + "/roms");
    put(s.outside() + "/one.sav", "a save");
    put(s.outside() + "/roms/game.bin", content(5000));
    const struct timespec times[2] = {{kOldTime, 0}, {kOldTime, 0}};
    ASSERT_EQ(utimensat(AT_FDCWD, (s.outside() + "/one.sav").c_str(), times, 0), 0);
    fs::create_symlink(s.outside() + "/one.sav", s.root() + "/my #1.sav");
    fs::create_symlink(s.outside() + "/roms", s.root() + "/roms");
}

void linksShow(Share& s) {
    makeLinks(s);
    put(s.root() + "/plain.txt", "plain");
    fs::create_directories(s.root() + "/a");
    fs::create_directories(s.root() + "/b");
    fs::create_symlink("roms", s.root() + "/a link to a link");
    fs::create_symlink("gone", s.root() + "/to nothing");
    fs::create_symlink("to itself", s.root() + "/to itself");
    fs::create_symlink(".", s.root() + "/to its folder");
    fs::create_symlink("..", s.root() + "/up");
    fs::create_symlink("../b", s.root() + "/a/to b");
    fs::create_symlink("../a", s.root() + "/b/to a");
    fs::create_symlink(s.root(), s.outside() + "/roms/back");
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    const std::vector<Entry> top = c.list("/");
    EXPECT_EQ(namesOf(top), (std::vector<std::string>{"a", "a link to a link", "b", "my #1.sav", "plain.txt", "roms"}));
    const Entry* save = find(top, "my #1.sav");
    ASSERT_TRUE(save != nullptr);
    EXPECT_FALSE(save->dir);
    EXPECT_EQ(save->size, 6u);
    EXPECT_EQ(save->mtime, kOldTime);
    EXPECT_EQ(c.read("/my #1.sav"), "a save");
    const Entry* roms = find(top, "roms");
    ASSERT_TRUE(roms != nullptr);
    EXPECT_TRUE(roms->dir);
    EXPECT_EQ(namesOf(c.list("/roms")), std::vector<std::string>{"game.bin"});
    EXPECT_TRUE(c.read("/roms/game.bin") == content(5000));
    EXPECT_EQ(namesOf(c.list("/a link to a link")), std::vector<std::string>{"game.bin"});
    EXPECT_EQ(namesOf(c.list("/a")), std::vector<std::string>{"to b"});
    EXPECT_EQ(c.list("/a/to b").size(), 0u);
    Entry e;
    EXPECT_EQ(c->stat("/roms", &e), 0);
    EXPECT_TRUE(e.dir);
    EXPECT_EQ(c->stat("/my #1.sav", &e), 0);
    EXPECT_EQ(e.size, 6u);
    EXPECT_EQ(c->stat("/to nothing", &e), -ENOENT);
}

void linksChange(Share& s) {
    makeLinks(s);
    fs::create_symlink("roms", s.root() + "/roms too");
    const std::string link = s.root() + "/my #1.sav";
    const std::string target = s.outside() + "/one.sav";
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    // Written in place: into the file it points to, and the link stays.
    EXPECT_EQ(c.upload("/my #1.sav", "written"), 0);
    EXPECT_TRUE(isLink(link));
    EXPECT_EQ(get(target), "written");
    // Renamed, then deleted: the link alone.
    c.list("/");
    EXPECT_EQ(c->rename("/my #1.sav", "/two.sav", false, true), 0);
    EXPECT_TRUE(isLink(s.root() + "/two.sav"));
    EXPECT_EQ(c->removeFile("/two.sav"), 0);
    EXPECT_FALSE(there(s.root() + "/two.sav"));
    EXPECT_EQ(get(target), "written");
    // A new file renamed over a link takes the link's place; what it pointed to stays.
    fs::create_symlink(target, link);
    put(s.root() + "/new.tmp", "new");
    c.list("/");
    EXPECT_EQ(c->rename("/new.tmp", "/my #1.sav", false, true), 0);
    EXPECT_FALSE(isLink(link));
    EXPECT_EQ(get(link), "new");
    EXPECT_EQ(get(target), "written");
    // A linked folder, through the file system: not empty, and still only the link goes.
    FsOptions fo;
    fo.spoolDir = s.spool();
    FsCore core(*c.b, fo, [] { return int64_t{0}; });
    EXPECT_EQ(core.rmdir("/roms too"), 0);
    EXPECT_FALSE(there(s.root() + "/roms too"));
    EXPECT_TRUE(isLink(s.root() + "/roms"));
    EXPECT_EQ(get(s.outside() + "/roms/game.bin").size(), 5000u);
}

// A share without links is listed as before: no request more.
void noLinksNoQuestions(Share& s) {
    fs::create_directories(s.root() + "/roms");
    for (int i = 0; i < 20; i++) put(s.root() + "/roms/" + std::to_string(i) + ".bin", "x");
    Client c(s);
    ASSERT_EQ(c.probe(), "");
    EXPECT_EQ(c.list("/").size(), 1u);
    EXPECT_EQ(c.list("/roms").size(), 20u);
    EXPECT_EQ(c.list("/").size(), 1u);
    const std::string sent = s.commands();
    EXPECT_NE(sent.find("\"CWD"), std::string::npos) << sent;
    EXPECT_EQ(sent.find("\"SIZE"), std::string::npos) << sent;
    EXPECT_LE(timesIn(sent, "\"PWD"), timesIn(sent, "\"USER")) << sent;   // curl's own, one a sign-in
}

// ---- Answers written down -------------------------------------------------------------------------

constexpr char kMulti[] = "207 Multi-Status";

struct Silence {
    std::chrono::seconds time{0};
    bool reads = true;
};

// A WebDAV server on 127.0.0.1 that knows the requests a case gave it, each with its answer, and says 404
// to every other. A request is its method and path, and a PROPFIND's depth: "PROPFIND /dav/roms/ 1".
// digest: it wants a Digest sign-in (any will do) and keeps its connections open.
class ScriptedDav {
 public:
    explicit ScriptedDav(bool digest = false) : digest_(digest) {
        fd_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t len = sizeof a;
        if (fd_ >= 0 && bind(fd_, reinterpret_cast<struct sockaddr*>(&a), sizeof a) == 0 && listen(fd_, 8) == 0 &&
            getsockname(fd_, reinterpret_cast<struct sockaddr*>(&a), &len) == 0) {
            port_ = ntohs(a.sin_port);
            thread_ = std::thread([this] { serve(); });
        }
    }
    ~ScriptedDav() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (fd_ >= 0) close(fd_);
    }
    ScriptedDav(const ScriptedDav&) = delete;
    ScriptedDav& operator=(const ScriptedDav&) = delete;

    bool ok() const { return port_ != 0; }
    Options options() const {
        Options o;
        o.host = "127.0.0.1";
        o.port = port_;
        o.path = "dav";
        return o;
    }

    // An answer to a request; the last one given counts. body: a multistatus's inside.
    void say(const std::string& request, const std::string& status, const std::string& body = "") {
        const std::string xml = body.empty() ? body : "<multistatus xmlns=\"DAV:\">" + body + "</multistatus>";
        set(request, status + "\r\nContent-Type: application/xml", xml);
    }
    void redirectTo(const std::string& request, const std::string& url) {
        set(request, "301 Moved Permanently\r\nLocation: " + url, "");
    }
    void redirect(const std::string& request, const std::string& path) {
        redirectTo(request, "http://127.0.0.1:" + std::to_string(port_) + path);
    }
    // Nothing is said to a request for this long, or until the client goes. reads: its body is taken first.
    void silent(const std::string& request, std::chrono::seconds time, bool reads = true) {
        const std::lock_guard<std::mutex> hold(lock_);
        silences_[request] = Silence{time, reads};
    }

    int asked(const std::string& request) {
        const std::lock_guard<std::mutex> hold(lock_);
        return static_cast<int>(std::count(asked_.begin(), asked_.end(), request));
    }
    // How many requests brought a user name and password.
    int signIns() const { return signIns_; }
    // The connection a request last came over: 1 is the first that was made; 0: it never came.
    int cameOver(const std::string& request) {
        const std::lock_guard<std::mutex> hold(lock_);
        const auto it = cameOver_.find(request);
        return it != cameOver_.end() ? it->second : 0;
    }

 private:
    void set(const std::string& request, const std::string& head, const std::string& body) {
        const std::lock_guard<std::mutex> hold(lock_);
        answers_[request] = whole(head, body);
    }

    std::string whole(const std::string& head, const std::string& body) const {
        return "HTTP/1.1 " + head + "\r\nContent-Length: " + std::to_string(body.size()) +
               (digest_ ? "" : "\r\nConnection: close") + "\r\n\r\n" + body;
    }

    static std::string header(const std::string& in, const std::string& name) {
        const std::string before = "\r\n" + name + ": ";
        const size_t at = in.find(before);
        if (at == std::string::npos) return "";
        const size_t from = at + before.size();
        return in.substr(from, in.find("\r\n", from) - from);
    }

    // "" until the request's first line is there.
    static std::string nameOf(const std::string& in) {
        const size_t path = in.find(' ');
        if (path == std::string::npos) return "";
        const std::string depth = header(in, "Depth");
        return in.substr(0, in.find(' ', path + 1)) + (depth.empty() ? "" : " " + depth);
    }

    Silence silenceAt(const std::string& request) {
        const std::lock_guard<std::mutex> hold(lock_);
        const auto it = silences_.find(request);
        return it != silences_.end() ? it->second : Silence();
    }

    void keepSilent(int c, std::chrono::seconds time) const {
        const auto until = std::chrono::steady_clock::now() + time;
        while (!stop_ && std::chrono::steady_clock::now() < until) {
            struct pollfd p;
            p.fd = c;
            p.events = POLLRDHUP;
            p.revents = 0;
            if (poll(&p, 1, 50) > 0) return;
        }
    }

    // Reads one request to its end, body and all: a connection closed on unread bytes is reset.
    std::string requestOn(int c) {
        std::string in;
        size_t need = std::string::npos;
        char buf[4096];
        while (in.size() < need) {
            const ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n <= 0) break;
            in.append(buf, static_cast<size_t>(n));
            const size_t end = in.find("\r\n\r\n");
            if (need == std::string::npos && end != std::string::npos) {
                need = end + 4 + strtoul(header(in, "Content-Length").c_str(), nullptr, 10);
                if (!header(in, "Authorization").empty()) signIns_++;
                if (!silenceAt(nameOf(in)).reads) break;
            }
        }
        return nameOf(in);
    }

    std::string answerTo(const std::string& request, bool signedIn, int connection) {
        const std::lock_guard<std::mutex> hold(lock_);
        asked_.push_back(request);
        cameOver_[request] = connection;
        if (digest_ && !signedIn) {
            return whole("401 Unauthorized\r\nWWW-Authenticate: Digest realm=\"test\", nonce=\"6f1c\", qop=\"auth\"", "");
        }
        const auto it = answers_.find(request);
        return it != answers_.end() ? it->second : whole("404 Not Found", "");
    }

    // One request and its answer; whether the connection stays open.
    bool serveOne(int c, int connection) {
        const int before = signIns_;
        const std::string request = requestOn(c);
        if (request.empty() && digest_) return false;   // the client has closed it
        keepSilent(c, silenceAt(request).time);
        const std::string out = answerTo(request, signIns_ != before, connection);
        size_t at = 0;
        while (at < out.size()) {
            const ssize_t n = send(c, out.data() + at, out.size() - at, MSG_NOSIGNAL);
            if (n <= 0) return false;
            at += static_cast<size_t>(n);
        }
        return digest_;
    }

    void serve() {
        std::map<int, int> kept;   // each connection's number
        int made = 0;
        while (!stop_) {
            std::vector<struct pollfd> all(1);
            all[0].fd = fd_;
            for (const auto& o : kept) {
                all.emplace_back();
                all.back().fd = o.first;
            }
            for (struct pollfd& p : all) p.events = POLLIN;
            if (poll(all.data(), all.size(), 50) <= 0) continue;
            for (const struct pollfd& p : all) {
                if (p.revents == 0) continue;
                int c = p.fd;
                if (c == fd_) {
                    c = accept(fd_, nullptr, nullptr);
                    if (c < 0) continue;
                    struct timeval patience;
                    patience.tv_sec = 5;
                    patience.tv_usec = 0;
                    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof patience);
                    kept[c] = ++made;
                }
                if (serveOne(c, kept[c])) continue;
                close(c);
                kept.erase(c);
            }
        }
        for (const auto& o : kept) close(o.first);
    }

    const bool digest_;
    int fd_ = -1;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<int> signIns_{0};
    std::mutex lock_;
    std::map<std::string, std::string> answers_;
    std::map<std::string, Silence> silences_;
    std::map<std::string, int> cameOver_;
    std::vector<std::string> asked_;
    std::thread thread_;
};

std::string folderAt(const std::string& href) {
    return "<response><href>" + href + "</href><propstat><prop><resourcetype><collection/></resourcetype></prop>"
           "<status>HTTP/1.1 200 OK</status></propstat></response>";
}

std::string lockedAt(const std::string& href) {
    return "<response><href>" + href + "</href><status>HTTP/1.1 423 Locked</status></response>";
}

// The share is /dav of a proxy that takes "/dav" off the path and leaves the answers as they are: the
// server behind it speaks of "/" and "/new/", and nothing answers there.
void behindAProxy(ScriptedDav& s) {
    s.say("PROPFIND /dav/ 0", kMulti, folderAt("/"));
    s.say("PROPFIND /dav/ 1", kMulti, folderAt("/") + folderAt("/new/"));
    s.say("PROPFIND /dav/new/ 0", kMulti, folderAt("/new/"));
    s.say("PROPFIND /dav/new/ 1", kMulti, folderAt("/new/"));
    s.redirect("PROPFIND /dav/new 0", "/new/");
    s.say("DELETE /dav/new/", "200 OK");
}

// ---- Redirects between http and https ------------------------------------------------------------

std::string probed(const Options& o) {
    Client c(o);
    return c.probe();
}

// The certificate is refused behind the redirect of a share without HTTPS, where the menu has no row to
// allow it; with HTTPS on, it has.
void certificateBehindARedirect(Share& s) {
    ScriptedDav plain;
    ASSERT_TRUE(plain.ok());
    plain.redirectTo("PROPFIND /dav/ 0", "https://127.0.0.1:" + std::to_string(s.options().port) + "/My%20share/");
    Options o = plain.options();
    EXPECT_EQ(probed(o), "protocol");
    o.user = kUser;
    o.password = kPassword;
    EXPECT_EQ(probed(o), "protocol");
    o = s.options();
    EXPECT_EQ(probed(o), "certificate");
    o.insecure = true;
    EXPECT_EQ(probed(o), "");
}

// The sign-in stays behind at the redirect, so the 401 there does not mean that it is wrong. Where none is
// asked for, the share works.
void signInBehindARedirect(Share& s) {
    ScriptedDav plain;
    ASSERT_TRUE(plain.ok());
    Options o = s.options();
    o.insecure = true;
    o.path = "to/" + std::to_string(plain.options().port);
    plain.say("PROPFIND /dav/ 0", "401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"");
    EXPECT_EQ(probed(o), "protocol");
    plain.say("PROPFIND /dav/ 0", kMulti, folderAt("/dav/"));
    EXPECT_EQ(probed(o), "");
    EXPECT_EQ(plain.asked("PROPFIND /dav/ 0"), 2);
    EXPECT_EQ(plain.signIns(), 0);
}

// ---- How long an upload may be quiet -------------------------------------------------------------

// What an upload of that many bytes came to, and in how many seconds. A server is given up after 3 s, and
// has a second more for each quietStep bytes once it has them all.
int timedUpload(ScriptedDav& s, const std::string& path, size_t size, uint64_t quietStep, double* seconds) {
    Options o = s.options();
    o.quietS = 3;
    o.quietStep = quietStep;
    Client c(o);
    const auto start = std::chrono::steady_clock::now();
    const int r = c.upload(path, std::string(size, 'x'));
    *seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return r;
}

}  // namespace

#define ON_EVERY_SERVER(name, check)                      \
    TEST(ShareServersDav, name) { on(Kind::Dav, check); } \
    TEST(ShareServersFtp, name) { on(Kind::Ftp, check); } \
    TEST(ShareServersOldFtp, name) { on(Kind::OldFtp, check); }

ON_EVERY_SERVER(SignIn, signIn)
ON_EVERY_SERVER(Names, names)
ON_EVERY_SERVER(Reads, reads)
ON_EVERY_SERVER(Writes, writes)
ON_EVERY_SERVER(ChangesInAListedFolder, changes)
ON_EVERY_SERVER(FoldersGoOnlyWhenEmpty, foldersGo)
ON_EVERY_SERVER(ABigFolder, bigFolder)

TEST(ShareServersDav, AnOldSaveIsKeptUntilTheNewOneIsWhole) { on(Kind::Dav, oldSaves); }

#define ON_EVERY_FTP_SERVER(name, check)                  \
    TEST(ShareServersFtp, name) { on(Kind::Ftp, check); } \
    TEST(ShareServersOldFtp, name) { on(Kind::OldFtp, check); }

ON_EVERY_FTP_SERVER(LinksShowWhatTheyPointTo, linksShow)
ON_EVERY_FTP_SERVER(ChangesToALinkLeaveItsTarget, linksChange)
ON_EVERY_FTP_SERVER(NoLinksNoQuestions, noLinksNoQuestions)
ON_EVERY_FTP_SERVER(WhereNothingIsDeletedOnePartStays, nothingDeleted)

TEST(ShareServersScripted, AnEmptyFolderBehindAProxyOpensAndGoes) {
    ScriptedDav s;
    ASSERT_TRUE(s.ok());
    behindAProxy(s);
    Client c(s.options());
    ASSERT_EQ(c.probe(), "");
    FsCore core(*c.b, FsOptions(), [] { return int64_t{0}; });
    std::vector<Entry> l;
    EXPECT_EQ(core.readdir("/new", &l), 0);
    EXPECT_TRUE(l.empty());
    EXPECT_EQ(core.rmdir("/new"), 0);
    EXPECT_EQ(s.asked("DELETE /dav/new/"), 1);
}

// One path in the listing, and it is not the folder's own: something may be in it.
TEST(ShareServersScripted, AFolderThatMayHoldSomethingStays) {
    ScriptedDav s;
    ASSERT_TRUE(s.ok());
    behindAProxy(s);
    Client c(s.options());
    ASSERT_EQ(c.probe(), "");
    FsCore core(*c.b, FsOptions(), [] { return int64_t{0}; });
    s.say("PROPFIND /dav/new/ 1", kMulti, folderAt("/new/psx/"));
    EXPECT_EQ(core.rmdir("/new"), -EIO);
    // The server lists the folder, then says that it is not there: not "gone", which a program would
    // answer with a new one.
    s.say("PROPFIND /dav/new/ 1", kMulti, folderAt("/new/"));
    s.say("PROPFIND /dav/new/ 0", "404 Not Found");
    EXPECT_EQ(core.rmdir("/new"), -EIO);
    EXPECT_EQ(s.asked("PROPFIND /dav/new/ 0"), 2);
    EXPECT_EQ(s.asked("DELETE /dav/new/"), 0);
}

// A 207 to a DELETE or a MOVE lists what was not done.
TEST(ShareServersScripted, WhatIsDoneInPartHasFailed) {
    ScriptedDav s;
    ASSERT_TRUE(s.ok());
    s.say("DELETE /dav/new/", kMulti, lockedAt("/new/a.sav"));
    s.say("DELETE /dav/a.sav", kMulti, lockedAt("/a.sav"));
    s.say("MOVE /dav/a.tmp", kMulti, lockedAt("/a.sav"));
    Client c(s.options());
    EXPECT_EQ(c->removeDir("/new"), -EBUSY);
    EXPECT_EQ(c->removeFile("/a.sav"), -EBUSY);
    EXPECT_EQ(c->rename("/a.tmp", "/a.sav", false, true), -EBUSY);
}

// A proxy whose server is off says 404 to everything: no save is missing for that.
TEST(ShareServersScripted, NothingIsMissingWhileTheShareIs) {
    ScriptedDav s;
    ASSERT_TRUE(s.ok());
    Client c(s.options());
    Entry e;
    std::vector<Entry> l;
    EXPECT_EQ(c->stat("/a.sav", &e), -EIO);
    EXPECT_EQ(c->list("/new", &l), -EIO);
    EXPECT_EQ(c->list("/", &l), -EIO);
    s.say("PROPFIND /dav/ 0", kMulti, folderAt("/"));
    EXPECT_EQ(c->stat("/a.sav", &e), -ENOENT);
    EXPECT_EQ(c->list("/new", &l), -ENOENT);
}

TEST(ShareServersDavTls, ACertificateBehindARedirectIsNotToBeAllowed) { on(Kind::DavTls, certificateBehindARedirect); }
TEST(ShareServersDavTls, ASignInBehindARedirectIsNotCalledWrong) { on(Kind::DavTls, signInBehindARedirect); }

// On the same scheme, host and port the sign-in goes along: the answer is taken as it is.
TEST(ShareServersScripted, ARedirectToTheSameSchemeIsFollowed) {
    ScriptedDav s;
    ASSERT_TRUE(s.ok());
    s.redirect("PROPFIND /dav/ 0", "/moved/");
    s.say("PROPFIND /moved/ 0", kMulti, folderAt("/moved/"));
    Options o = s.options();
    o.user = kUser;
    o.password = kPassword;
    EXPECT_EQ(probed(o), "");
    s.say("PROPFIND /moved/ 0", "401 Unauthorized");
    EXPECT_EQ(probed(o), "signin");
}

// curl leaves the sign-in behind at another port and at another host too. With only the host changed the
// port and the encryption setting are right, which Nano's text for "protocol" says to check.
TEST(ShareServersScripted, ASignInLeftAtAnotherPortOrHostIsNotCalledWrong) {
    constexpr char kRefused[] = "401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"";
    ScriptedDav s;
    ScriptedDav other;
    ASSERT_TRUE(s.ok() && other.ok());
    Options o = s.options();
    o.user = kUser;
    o.password = kPassword;
    s.redirectTo("PROPFIND /dav/ 0", "http://127.0.0.1:" + std::to_string(other.options().port) + "/moved/");
    other.say("PROPFIND /moved/ 0", kRefused);
    EXPECT_EQ(probed(o), "protocol");
    other.say("PROPFIND /moved/ 0", kMulti, folderAt("/moved/"));
    EXPECT_EQ(probed(o), "");
    EXPECT_EQ(other.signIns(), 0);
    s.redirectTo("PROPFIND /dav/ 0", "http://localhost:" + std::to_string(o.port) + "/moved/");
    s.say("PROPFIND /moved/ 0", kRefused);
    EXPECT_EQ(probed(o), "failed");
    EXPECT_EQ(s.signIns(), 0);
}

// curl measures the speed over some seconds, so it ends a quiet transfer up to 6 s after its time.
TEST(ShareServersScripted, ABigUploadsAnswerMayTakeLonger) {
    ScriptedDav s;
    ASSERT_TRUE(s.ok());
    s.say("PUT /dav/game.iso", "201 Created");
    s.silent("PUT /dav/game.iso", std::chrono::seconds(12));
    double seconds = 0;
    EXPECT_EQ(timedUpload(s, "/game.iso", 8u << 20, 256u << 10, &seconds), 0);
    EXPECT_GE(seconds, 12.0);
}

TEST(ShareServersScripted, ASmallUploadsAnswerMayNot) {
    ScriptedDav s;
    ASSERT_TRUE(s.ok());
    s.say("PUT /dav/x.sav", "201 Created");
    s.silent("PUT /dav/x.sav", std::chrono::seconds(30));
    double seconds = 0;
    EXPECT_EQ(timedUpload(s, "/x.sav", 1000, 256u << 10, &seconds), -ETIMEDOUT);
    EXPECT_LT(seconds, 20.0);
}

// The longer time is for the answer: in the middle of the file the server is given up as ever.
TEST(ShareServersScripted, AServerThatStopsInABigUploadIsGone) {
    ScriptedDav s;
    ASSERT_TRUE(s.ok());
    s.silent("PUT /dav/game.iso", std::chrono::seconds(60), false);
    double seconds = 0;
    EXPECT_EQ(timedUpload(s, "/game.iso", 32u << 20, 256u << 10, &seconds), -ETIMEDOUT);
    EXPECT_LT(seconds, 20.0);
}

// Its connection is watched while the answer is awaited, which curl sets up only on a new one. With Digest
// the file goes out at the second try, and that must not take the connection of an earlier request.
TEST(ShareServersScripted, ABigUploadHasAConnectionOfItsOwn) {
    ScriptedDav s(true);
    ASSERT_TRUE(s.ok());
    s.say("PROPFIND /dav/ 0", kMulti, folderAt("/dav/"));
    s.say("PUT /dav/game.iso", "201 Created");
    s.say("PUT /dav/x.sav", "201 Created");
    Options o = s.options();
    o.user = kUser;
    o.password = kPassword;
    o.quietStep = 1000;
    Client c(o);
    ASSERT_EQ(c.probe(), "");
    EXPECT_EQ(s.cameOver("PROPFIND /dav/ 0"), 1);
    EXPECT_EQ(c.upload("/game.iso", std::string(1000, 'x')), 0);
    EXPECT_EQ(s.cameOver("PUT /dav/game.iso"), 2);
    EXPECT_EQ(c.upload("/x.sav", std::string(999, 'x')), 0);
    EXPECT_EQ(s.cameOver("PUT /dav/x.sav"), 1);
}

TEST(ShareServersOldFtp, ListsWithList) {
    on(Kind::OldFtp, [](Share& s) {
        put(s.root() + "/a.txt", "a");
        Client c(s);
        EXPECT_EQ(c.list("/").size(), 1u);
        EXPECT_EQ(c.list("/").size(), 1u);
        const std::string sent = s.commands();
        EXPECT_NE(sent.find("\"LIST"), std::string::npos) << sent;
        // Asked for MLSD once, then never again.
        EXPECT_EQ(sent.find("\"MLSD"), sent.rfind("\"MLSD")) << sent;
    });
}

// The folder's listing alone could be a padded one; the share's own, read first, shows that it is not.
TEST(ShareServersOldFtp, ANameThatStartsWithASpaceIsTheFiles) {
    on(Kind::OldFtp, [](Share& s) {
        fs::create_directories(s.root() + "/snes");
        put(s.root() + "/snes/ Aladdin.zip", "game");
        Client c(s);
        ASSERT_EQ(c.probe(), "");
        const std::vector<Entry> l = c.list("/snes");
        ASSERT_EQ(l.size(), 1u);
        EXPECT_EQ(l[0].name, " Aladdin.zip");
        EXPECT_EQ(c->removeFile("/snes/" + l[0].name), 0);
        EXPECT_FALSE(there(s.root() + "/snes/ Aladdin.zip"));
    });
}
