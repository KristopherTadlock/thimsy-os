// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Debug.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <dirent.h>
#include <string>
#include <utility>
#include <vector>

#include "core/Accounts.h"     // kNanoUid: Nano's password file is its own
#include "io/Proc.h"
#include "modules/Battery.h"   // kPromptDir: NanoPrompt's folder
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {
namespace debug {
namespace {

std::string trimmed(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}
std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string jsonString(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out += '\\', out += (char)c;
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); out += b; }
        else out += (char)c;
    }
    return out + "\"";
}
bool allDigits(const std::string& s) {
    if (s.empty() || s.size() > 18) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}
std::vector<std::string> split(const std::string& value, char sep) {
    std::vector<std::string> f;
    size_t i = 0;
    for (;;) {
        size_t j = value.find(sep, i);
        if (j == std::string::npos) {
            f.push_back(value.substr(i));
            return f;
        }
        f.push_back(value.substr(i, j - i));
        i = j + 1;
    }
}
int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
// STATUS writes a network's name escaped (wpa_supplicant's printf_encode): \" and \\, and \xNN for
// each byte of a letter that is not ASCII. Those are undone; an escaped control character stays as
// written, so none reaches the question or the log.
std::string networkName(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char c = s[i + 1];
            if (c == '\\' || c == '"') {
                out += c;
                i += 1;
                continue;
            }
            if (c == 'x' && i + 3 < s.size() && hexValue(s[i + 2]) >= 8 && hexValue(s[i + 3]) >= 0) {
                out += static_cast<char>(hexValue(s[i + 2]) * 16 + hexValue(s[i + 3]));
                i += 3;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}
Hooks& hooks() { static Hooks h; return h; }

}  // namespace

bool validHash(const std::string& h) {
    // D50ssh's valid_hash: '$', one of [0-9a-z], anything, '$', at least one more character; and
    // only [A-Za-z0-9./$=] throughout.
    if (h.size() < 4 || h[0] != '$') return false;
    if (!((h[1] >= '0' && h[1] <= '9') || (h[1] >= 'a' && h[1] <= 'z'))) return false;
    const size_t second = h.find('$', 2);
    if (second == std::string::npos || second + 1 >= h.size()) return false;
    for (char c : h) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '/' || c == '$' || c == '=';
        if (!ok) return false;
    }
    return true;
}

bool passwordOwn(const std::string& hashText) {
    const std::string hash = trimmed(hashText.substr(0, hashText.find('\n')));
    return validHash(hash) && hash != kDefaultHash;
}

bool credentialSet(const std::string& hashText, const std::string& authorizedKeys) {
    if (passwordOwn(hashText)) return true;
    size_t i = 0;
    while (i < authorizedKeys.size()) {
        size_t j = authorizedKeys.find('\n', i);
        if (j == std::string::npos) j = authorizedKeys.size();
        const std::string line = trimmed(authorizedKeys.substr(i, j - i));
        if (!line.empty() && line[0] != '#') return true;
        i = j + 1;
    }
    return false;
}

bool trustedContains(const std::string& list, const std::string& bssid) {
    const std::string want = lower(trimmed(bssid));
    if (want.empty()) return false;
    std::string l = list;
    std::replace(l.begin(), l.end(), ',', '\n');
    for (const std::string& item : split(l, '\n')) {
        if (lower(trimmed(item)) == want) return true;
    }
    return false;
}

std::string trustedAdd(const std::string& list, const std::string& bssid) {
    const std::string b = lower(trimmed(bssid));
    if (b.empty() || trustedContains(list, b)) return list;
    std::string out = list;
    if (!out.empty() && out.back() != '\n') out += '\n';
    return out + b + "\n";
}

std::string promptRequestJson(long long id, const std::string& nonce, const std::string& ssid,
                              const std::string& bssid) {
    return "{\"v\":1,\"id\":" + std::to_string(id) + ",\"type\":\"adb_wifi\",\"nonce\":" + jsonString(nonce) +
           ",\"timeout_ms\":120000,\"args\":{\"ssid\":" + jsonString(ssid) + ",\"bssid\":" + jsonString(bssid) +
           "},\"checkbox\":{\"id\":\"always\"},\"options\":[\"deny\",\"allow\"],\"default\":\"deny\"}";
}

PromptReply parsePromptReply(const std::string& value, long long id, long long seq, const std::string& nonce) {
    // <id>.<seq>|<nonce or ->|answer|<shownMs>|allow|deny|<pressMs>|always=<0|1>: seven fields.
    PromptReply r;
    const std::vector<std::string> f = split(value, '|');
    if (f.size() != 7) return r;
    if (f[0] != std::to_string(id) + "." + std::to_string(seq) || f[2] != "answer") return r;
    if (!allDigits(f[3]) || !allDigits(f[5])) return r;
    if (f[6] != "always=0" && f[6] != "always=1") return r;
    if (f[4] == "allow") {
        if (nonce.empty() || f[1] != nonce) return r;   // an allow must carry the nonce
        r.answered = true;
        r.allow = true;
        r.always = f[6] == "always=1";
    } else if (f[4] == "deny") {
        r.answered = true;
    }
    return r;
}

bool validNonce(const std::string& s) {
    if (s.size() != 16) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

bool passwordLine(const std::string& fileText, std::string* line) {
    if (fileText.find('\0') != std::string::npos) return false;
    std::string l = fileText.substr(0, fileText.find('\n'));
    if (!l.empty() && l.back() == '\r') l.pop_back();
    if (l.empty()) return false;
    *line = l;
    return true;
}

std::pair<std::string, std::string> parseWpaStatus(const std::string& reply) {
    std::pair<std::string, std::string> out;
    bool completed = false;
    size_t i = 0;
    while (i < reply.size()) {
        size_t j = reply.find('\n', i);
        if (j == std::string::npos) j = reply.size();
        const std::string line = reply.substr(i, j - i);
        if (line.compare(0, 5, "ssid=") == 0) out.first = networkName(line.substr(5));
        else if (line.compare(0, 6, "bssid=") == 0) out.second = line.substr(6);
        else if (line == "wpa_state=COMPLETED") completed = true;
        i = j + 1;
    }
    if (!completed) return {};
    return out;
}

void setHooksForTest(Hooks h) { hooks() = std::move(h); }

namespace {

constexpr int kTimerWifi = 1;
constexpr int kFdWpa = 1;
constexpr long long kSeq = 1;   // one show per request id
constexpr const char* kDeferredLog = "/run/thimsy/log/deferred.log";
constexpr const char* kD50ssh = "/etc/init.d/deferred/D50ssh";
constexpr const char* kSshPasswd = "/usr/sbin/thimsy-ssh-passwd";

// A regular file, read without following a link (its folders checked by the caller); "" when it
// is missing, a link, not a regular file or bigger than max.
std::string readNoFollow(const std::string& path, size_t max) {
    std::string text;
    if (!readRegularFile(path, &text, max)) return {};
    return text;
}

class DebugModule : public Module {
 public:
    const char* name() const override { return "Debug"; }

    void declare(Declarations& d) override {
        d.verb("debug:").watch(kUsbDebugKey).watch(kSshEnabledKey).watch(kReplyKey);
        d.sleepStep(SleepPhase::PreSuspend, sleeprank::kWifi, "wifi");
    }

    bool start(Context& ctx) override {
        std::string props;
        if (readFile(ctx.path("/usr/share/thimsy/build.props"), &props)) {
            size_t i = 0;
            while (i < props.size()) {
                size_t j = props.find('\n', i);
                if (j == std::string::npos) j = props.size();
                const std::string line = trimmed(props.substr(i, j - i));
                const size_t eq = line.find('=');
                // D50ssh's thimsy_build_prop: the last ro.thimsy.build.type line wins.
                if (eq != std::string::npos && line.compare(0, eq, "ro.thimsy.build.type") == 0)
                    devImage_ = line.substr(eq + 1) == "dev";
                i = j + 1;
            }
        }
        evaluate(ctx);
        return true;
    }

    // SSH is a system service (D50ssh at boot follows the same switches), so it outlives a session
    // that stops or restarts: a debug shell is most useful exactly then. Only what the session
    // decides goes: the open question, and Wi-Fi's admission (fails closed until a session asks).
    void stop(Context& ctx) override {
        cancelAsk(ctx);
        closeWpa(ctx);
        ctx.cancelTimer(kTimerWifi);
        ctx.store().set(kTrustedNowKey, "0");
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        if (r.arg == "password-set") return publishCredential(ctx) ? "ok" : "error:no";
        static const std::string kSet = "set-password:";
        if (r.arg.compare(0, kSet.size(), kSet) == 0) return setPassword(ctx, r, r.arg.substr(kSet.size()));
        return "error:unknown request debug:" + r.arg;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string&) override {
        if (key == kReplyKey) {
            promptReply(ctx);
            return;
        }
        startFailed_ = false;   // a switch changed: a start that failed may be tried again
        evaluate(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerWifi) wifiTick(ctx);
    }

    void onFdReady(Context& ctx, int fd, int id) override {
        if (id != kFdWpa || fd != wpaFd_) return;
        char buf[4096];
        for (;;) {
            const ssize_t n = recv(wpaFd_, buf, sizeof buf - 1, MSG_DONTWAIT);
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
            if (n <= 0) {   // wpa_supplicant went away: the next look says whether for long
                closeWpa(ctx);
                return;
            }
            buf[n] = 0;
            if (buf[0] == '<') continue;   // an event line (nothing attached: none expected)
            if (!wpaPending_) continue;    // a late answer to a query already given up on
            wpaPending_ = false;
            onWifi(ctx, parseWpaStatus(std::string(buf, static_cast<size_t>(n))));
            if (wpaFd_ < 0) return;        // onWifi turned Wireless Debugging off
        }
    }

    // Wi-Fi stops for a sleep, and the device may wake on another network: nobody comes in over
    // Wi-Fi until a look has found the allowed one again. That it is away now is no leaving, so the
    // looks that missed it are counted anew after each sleep.
    void onSleepStep(Context& ctx, SleepPhase, const std::string&) override {
        if (!wifiOn_) return;
        closeWpa(ctx);
        joined_ = false;
        awayLooks_ = 0;
        admit(ctx);
    }

 private:
    // ---- the credential ----

    bool publishCredential(Context& ctx) {
        const std::string hash = readNoFollow(ctx.path(kHashFile), 4096);
        std::string keys;
        // S00base binds this folder over /root: the data partition's copy is what dropbear reads.
        const std::string home = ctx.path(kHomeRoot);
        bool linked = false;
        for (const std::string& p : {home, home + "/root", home + "/root/.ssh"}) {
            struct stat st;
            if (lstat(p.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) linked = true;
        }
        if (!linked) keys = readNoFollow(home + "/root/.ssh/authorized_keys", 1 << 20);
        const bool set = credentialSet(hash, keys);
        ctx.store().set(kCredentialKey, set ? "1" : "0");
        ctx.store().set(kPasswordKey, passwordOwn(hash) ? "1" : "0");
        return set;
    }

    // Nano's password, from its file in its own folder: a regular file of Nano's (or this
    // process's), of one name, at most kMaxPasswordFile bytes, opened without following a link
    // or waiting on a FIFO. The name goes whatever it was.
    bool takePasswordFile(Context& ctx, const std::string& nonce, std::string* text, std::string* err) {
        const std::string dir = ctx.path(kNanoDir);
        const int dfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (dfd < 0) {
            *err = std::string("cannot open ") + kNanoDir + ": " + strerror(errno);
            return false;
        }
        const std::string name = std::string(kPasswordFilePrefix) + nonce;
        const int fd = openat(dfd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            *err = "no password file";
            unlinkat(dfd, name.c_str(), 0);   // a link or a FIFO left under the name
            close(dfd);
            return false;
        }
        struct stat st;
        bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (st.st_uid == kNanoUid || st.st_uid == geteuid()) &&
                  st.st_nlink == 1 && st.st_size >= 0 && static_cast<size_t>(st.st_size) <= kMaxPasswordFile;
        unlinkat(dfd, name.c_str(), 0);
        close(dfd);
        if (!ok) {
            close(fd);
            *err = "the password file is not one Nano made";
            return false;
        }
        char buf[kMaxPasswordFile + 1];
        size_t got = 0;
        while (got < sizeof buf) {
            const ssize_t n = read(fd, buf + got, sizeof buf - got);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            got += static_cast<size_t>(n);
        }
        close(fd);
        if (got > kMaxPasswordFile) {
            memset(buf, 0, sizeof buf);
            *err = "the password file is too long";
            return false;
        }
        text->assign(buf, got);
        memset(buf, 0, sizeof buf);
        return true;
    }

    // debug:set-password:<nonce>: the line goes to thimsy-ssh-passwd --stdin on a pipe, as root
    // (Nano runs as nano and cannot write root's hash or bind the shadow). Answered when it ends.
    std::string setPassword(Context& ctx, const Request& r, const std::string& nonce) {
        if (!validNonce(nonce)) return "error:bad nonce";
        if (pwBusy_) return "error:a password is being set";
        std::string text, err, line;
        if (!takePasswordFile(ctx, nonce, &text, &err)) {
            ctx.log("set-password: " + err);
            return "error:" + err;
        }
        const bool have = passwordLine(text, &line);
        std::fill(text.begin(), text.end(), '\0');
        if (!have) return "error:empty password";
        int p[2];
        if (pipe2(p, O_CLOEXEC) != 0) {
            std::fill(line.begin(), line.end(), '\0');
            return std::string("error:pipe: ") + strerror(errno);
        }
        line += '\n';
        // At most 257 bytes: the pipe takes them whole before the child starts.
        const ssize_t n = write(p[1], line.data(), line.size());
        const bool written = n == static_cast<ssize_t>(line.size());
        std::fill(line.begin(), line.end(), '\0');
        close(p[1]);
        if (!written) {
            close(p[0]);
            return "error:pipe write";
        }
        SpawnSpec s;
        s.argv = {ctx.tool(kSshPasswd), "--stdin"};
        s.logFile = ctx.path(kDeferredLog);
        const int in = p[0];
        s.preExec = [in](std::string* why) {
            if (dup2(in, 0) < 0) {
                *why = std::string("dup2: ") + strerror(errno);
                return false;
            }
            return true;
        };
        pwBusy_ = true;
        pwReq_ = r;
        const pid_t pid = ctx.spawn(std::move(s), [this, &ctx](pid_t, int status) { passwordDone(ctx, exitCodeOf(status)); });
        close(p[0]);
        if (pid < 0) {
            pwBusy_ = false;
            return "error:cannot run thimsy-ssh-passwd";
        }
        ctx.log("setting root's SSH password (thimsy-ssh-passwd)");
        return "";
    }

    void passwordDone(Context& ctx, int code) {
        pwBusy_ = false;
        // thimsy-ssh-passwd puts the hash into a running SSH itself (D50ssh password).
        publishCredential(ctx);
        if (code == 0) {
            ctx.log("root's SSH password set");
            ctx.answer(pwReq_, "ok");
        } else if (code == kPublicStatus) {
            ctx.log("root's SSH password not set: the published default is refused");
            ctx.answer(pwReq_, kPublicAnswer);
        } else {
            ctx.log("thimsy-ssh-passwd exited " + std::to_string(code));
            ctx.answer(pwReq_, "error:thimsy-ssh-passwd exited " + std::to_string(code));
        }
        evaluate(ctx);
    }

    // ---- the switches ----

    void evaluate(Context& ctx) {
        const bool cred = publishCredential(ctx);
        const std::string w = ctx.store().get(kSshEnabledKey);
        // Dev images keep D50ssh's default (OA-3): an unset switch is on, on any LAN, asked nothing.
        const bool devDefault = devImage_ && w.empty();
        const bool wifi = w == "1" || devDefault;
        const bool usb = ctx.store().get(kUsbDebugKey) == "1";
        // The credential rule's backstop: Nano refuses the toggle, but a key set any other way must
        // not start SSH on the public default password. Dev images keep their public default.
        if ((usb || wifi) && !cred && !devImage_) {
            ctx.log("debugging on with no password or key of the user's own: refusing");
            wifiOff(ctx);
            wantSsh(ctx, false);
            if (usb) ctx.store().set(kUsbDebugKey, "0");
            if (w == "1") ctx.store().set(kSshEnabledKey, "0");
            return;
        }
        if (!wifi) {
            wifiOff(ctx);
        } else if (devDefault) {
            cancelAsk(ctx);
            closeWpa(ctx);
            ctx.cancelTimer(kTimerWifi);
            wifiOn_ = false;
            joined_ = false;
            ctx.store().set(kTrustedNowKey, "1");
        } else {
            admit(ctx);
            if (!wifiOn_) {
                wifiOn_ = true;
                wifiTick(ctx);   // read the network now, then every kWifiPollMs
            }
        }
        wantSsh(ctx, usb || wifi);
    }

    // Wireless Debugging is off: nothing is polled, nothing asked, no Wi-Fi peer admitted.
    void wifiOff(Context& ctx) {
        cancelAsk(ctx);
        closeWpa(ctx);
        ctx.cancelTimer(kTimerWifi);
        wifiOn_ = false;
        joined_ = false;
        awayLooks_ = 0;
        allowedBssid_.clear();
        ctx.store().set(kTrustedNowKey, "0");
    }

    // Wi-Fi peers come in only while the last look found the network that is allowed.
    void admit(Context& ctx) {
        ctx.store().set(kTrustedNowKey, joined_ && !allowedBssid_.empty() ? "1" : "0");
    }

    // ---- D50ssh, one action at a time ----

    void wantSsh(Context& ctx, bool want) {
        wantSsh_ = want;
        if (!want) startFailed_ = false;
        runSshAction(ctx);
    }

    void runSshAction(Context& ctx) {
        if (actionBusy_) return;   // its end runs this again with the latest wanted state
        if (sshKnown_ && wantSsh_ == sshRunning_) return;
        if (wantSsh_ && startFailed_) return;   // until a switch changes
        const std::string action = wantSsh_ ? "start" : "stop";
        SpawnSpec s;
        s.argv = {ctx.tool(kD50ssh), action};
        s.logFile = ctx.path(kDeferredLog);
        actionBusy_ = true;
        const pid_t pid =
            ctx.spawn(std::move(s), [this, &ctx, action](pid_t, int status) { sshDone(ctx, action, exitCodeOf(status)); });
        if (pid < 0) {
            actionBusy_ = false;
            ctx.log("cannot run D50ssh " + action);
            if (wantSsh_) startFailed_ = true;
        }
    }

    void sshDone(Context& ctx, const std::string& action, int code) {
        actionBusy_ = false;
        sshKnown_ = true;
        if (action == "start") {
            sshRunning_ = code == 0;
            if (code != 0) {
                ctx.log("D50ssh start exited " + std::to_string(code) + ": SSH is off");
                startFailed_ = true;
            }
        } else {
            sshRunning_ = false;
            if (code != 0) ctx.log("D50ssh stop exited " + std::to_string(code));
        }
        runSshAction(ctx);
    }

    // ---- the joined network ----

    void wifiTick(Context& ctx) {
        if (!wifiOn_) return;
        ctx.setTimerIn(kTimerWifi, kWifiPollMs);
        if (hooks().wifiNow) {
            onWifi(ctx, hooks().wifiNow());
            return;
        }
        const bool unanswered = wpaPending_;   // in a whole period: wpa_supplicant is gone or stuck
        if (unanswered) closeWpa(ctx);
        const bool sent = sendStatus(ctx);
        if (unanswered || !sent) onWifi(ctx, {});
    }

    // STATUS to D30net's wpa_supplicant (/run/wpa_supplicant/<iface>) on a non-blocking datagram
    // socket bound to an abstract name the kernel picks (nothing made in /tmp or the root); the
    // answer comes through onFdReady.
    bool sendStatus(Context& ctx) {
        if (wpaFd_ < 0) {
            const std::string dir = ctx.path("/run/wpa_supplicant");
            DIR* d = opendir(dir.c_str());
            if (!d) return false;
            std::string iface;
            while (dirent* e = readdir(d)) {
                if (e->d_name[0] == '.') continue;
                if (iface.empty() || strcmp(e->d_name, "wlan0") == 0) iface = e->d_name;
            }
            closedir(d);
            const std::string remotePath = dir + "/" + iface;
            sockaddr_un remote{};
            if (iface.empty() || remotePath.size() >= sizeof remote.sun_path) return false;
            const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
            if (fd < 0) return false;
            sockaddr_un local{};
            local.sun_family = AF_UNIX;
            remote.sun_family = AF_UNIX;
            memcpy(remote.sun_path, remotePath.c_str(), remotePath.size() + 1);
            // Autobind: an address length of the family alone gives an abstract name.
            if (bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(sa_family_t)) != 0 ||
                connect(fd, reinterpret_cast<sockaddr*>(&remote), sizeof remote) != 0 || !ctx.watchFd(fd, kFdWpa)) {
                close(fd);
                return false;
            }
            wpaFd_ = fd;
        }
        if (send(wpaFd_, "STATUS", 6, MSG_DONTWAIT) != 6) {
            closeWpa(ctx);
            return false;
        }
        wpaPending_ = true;
        return true;
    }

    void closeWpa(Context& ctx) {
        wpaPending_ = false;
        if (wpaFd_ < 0) return;
        ctx.unwatchFd(wpaFd_);
        close(wpaFd_);
        wpaFd_ = -1;
    }

    // The joined network (empty bssid: none, or wpa_supplicant did not say). Leaving the network
    // turns Wireless Debugging off, as Android does; a network not trusted is asked about once.
    // Wi-Fi is also away for a moment in a roam and for several seconds after every sleep (D30net
    // stops it), so only kLeftLooks looks in a row without a network are a leaving. Nobody is
    // admitted from the first of them on.
    void onWifi(Context& ctx, const std::pair<std::string, std::string>& now) {
        if (!wifiOn_) return;
        if (now.second.empty()) {
            if (askedBssid_.empty() && allowedBssid_.empty()) return;
            joined_ = false;
            admit(ctx);
            if (++awayLooks_ < kLeftLooks) return;
            ctx.log("left the Wi-Fi network: Wireless Debugging off");
            wifiOff(ctx);
            ctx.store().set(kSshEnabledKey, "0");
            return;
        }
        const bool back = !joined_;
        joined_ = true;
        awayLooks_ = 0;
        if (allowedBssid_ == now.second) {
            if (back) admit(ctx);
            return;
        }
        if (!allowedBssid_.empty()) {   // another network: what was allowed there is not here
            allowedBssid_.clear();
            ctx.store().set(kTrustedNowKey, "0");
        }
        if (trustedContains(readNoFollow(ctx.path(kTrustedFile), 1 << 20), now.second)) {
            cancelAsk(ctx);
            allowedBssid_ = now.second;
            admit(ctx);
            return;
        }
        if (askedBssid_ != now.second) ask(ctx, now.first, now.second);
    }

    std::string freshNonce() {
        if (hooks().nonce) return hooks().nonce();
        unsigned char raw[8];
        const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return {};
        const ssize_t n = read(fd, raw, sizeof raw);
        close(fd);
        if (n != static_cast<ssize_t>(sizeof raw)) return {};
        static const char kHex[] = "0123456789abcdef";
        std::string out;
        for (unsigned char b : raw) {
            out += kHex[b >> 4];
            out += kHex[b & 0xf];
        }
        return out;
    }

    void ask(Context& ctx, const std::string& ssid, const std::string& bssid) {
        cancelAsk(ctx);
        // A fresh random nonce per question: an allow reply must carry it.
        const std::string nonce = freshNonce();
        if (!validNonce(nonce)) {
            ctx.log("cannot ask about the Wi-Fi network: no random nonce");
            return;
        }
        if (promptId_ == 0) promptId_ = static_cast<long long>(ctx.now() / 1000);
        ++promptId_;
        const std::string dir = ctx.path(kPromptDir);
        std::string err;
        if (!makeDirs(dir, 0755) ||
            !writeFileAtomic(dir + "/current.json", promptRequestJson(promptId_, nonce, ssid, bssid),
                             AtomicWriteOptions{0644, false}, &err)) {
            ctx.log("cannot ask about the Wi-Fi network: " + err);
            return;
        }
        nonce_ = nonce;
        askedBssid_ = bssid;
        ctx.store().set(kReqKey, std::to_string(promptId_) + "." + std::to_string(kSeq));
        ctx.log("asking about Wireless Debugging on " + ssid + " (" + bssid + ")");
    }

    // The question no longer matters (answered, Wireless Debugging off, the network left or
    // changed): NanoPrompt's "<id>.<seq>|cancel" takes it down, as system_server cancels a
    // superseded prompt.
    void cancelAsk(Context& ctx) {
        if (askedBssid_.empty()) return;
        ctx.store().set(kReqKey, std::to_string(promptId_) + "." + std::to_string(kSeq) + "|cancel");
        askedBssid_.clear();
        nonce_.clear();
    }

    // "Always allow on this network": the BSSID joins the trusted file (root's 0700 SSH folder).
    void trust(Context& ctx, const std::string& bssid) {
        const std::string path = ctx.path(kTrustedFile);
        const std::string list = trustedAdd(readNoFollow(path, 1 << 20), bssid);
        std::string err;
        const std::string dir = path.substr(0, path.rfind('/'));
        if (!makeDirs(dir, 0700) || !writeFileAtomic(path, list, AtomicWriteOptions{0600, true}, &err))
            ctx.log("cannot keep the trusted network " + bssid + ": " + err);
    }

    void promptReply(Context& ctx) {
        if (askedBssid_.empty()) return;
        const PromptReply r = parsePromptReply(ctx.store().get(kReplyKey), promptId_, kSeq, nonce_);
        if (!r.answered) return;
        const std::string bssid = askedBssid_;
        // Withdrawn once answered, as system_server does: the next Nano to take the pop-ups over (the
        // overlay of a game started later) reads the request that stands and would ask it again.
        cancelAsk(ctx);
        if (r.allow) {
            if (r.always) trust(ctx, bssid);
            allowedBssid_ = bssid;
            admit(ctx);   // not yet when the network is away just now
            ctx.log(std::string("Wireless Debugging allowed on ") + bssid + (r.always ? " (always)" : ""));
        } else {
            ctx.log("Wireless Debugging denied on " + bssid + ": turning it off");
            wifiOff(ctx);
            ctx.store().set(kSshEnabledKey, "0");
        }
    }

    bool devImage_ = false;
    // D50ssh: what is wanted, what it last did, and whether an action runs now.
    bool wantSsh_ = false;
    bool sshKnown_ = false;   // false until the first action ends: the first evaluate always acts
    bool sshRunning_ = false;
    bool actionBusy_ = false;
    bool startFailed_ = false;
    // Wireless Debugging.
    bool wifiOn_ = false;     // on and polled (not the dev default)
    int wpaFd_ = -1;
    bool wpaPending_ = false;
    bool joined_ = false;     // the last look found a network
    int awayLooks_ = 0;       // looks in a row that found none, while one is asked about or allowed
    std::string askedBssid_, allowedBssid_, nonce_;
    long long promptId_ = 0;
    // A password being set.
    bool pwBusy_ = false;
    Request pwReq_;
};

}  // namespace
}  // namespace debug

std::unique_ptr<Module> makeDebugModule() { return std::unique_ptr<Module>(new debug::DebugModule()); }

}  // namespace session
}  // namespace thimsy
