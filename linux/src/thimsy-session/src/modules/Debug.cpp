// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Debug.h"

#include <cctype>
#include <dirent.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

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
Hooks& hooks() { static Hooks h; return h; }

}  // namespace

bool credentialSet(const std::string& hashText, const std::string& authorizedKeys) {
    const std::string hash = trimmed(hashText);
    if (!hash.empty() && hash != kDefaultHash) return true;
    return !trimmed(authorizedKeys).empty();
}

bool trustedContains(const std::string& list, const std::string& bssid) {
    const std::string want = lower(trimmed(bssid));
    size_t i = 0;
    while (i <= list.size()) {
        size_t j = list.find(',', i);
        if (j == std::string::npos) j = list.size();
        if (lower(trimmed(list.substr(i, j - i))) == want && !want.empty()) return true;
        if (j == list.size()) break;
        i = j + 1;
    }
    return false;
}

std::string trustedAdd(const std::string& list, const std::string& bssid) {
    if (trustedContains(list, bssid)) return list;
    const std::string b = lower(trimmed(bssid));
    return list.empty() ? b : list + "," + b;
}

std::string promptRequestJson(long long id, const std::string& nonce, const std::string& ssid,
                              const std::string& bssid) {
    return "{\"v\":1,\"id\":" + std::to_string(id) +
           ",\"type\":\"adb_wifi\",\"nonce\":" + jsonString(nonce) +
           ",\"timeout_ms\":120000,\"args\":{\"ssid\":" + jsonString(ssid) +
           ",\"bssid\":" + jsonString(bssid) + "},\"checkbox\":{\"id\":\"always\"}}";
}

PromptReply parsePromptReply(const std::string& value, long long id, const std::string& nonce) {
    // <id>.<seq>|<nonce or ->|answer|<shownMs>|allow|deny|<pressMs>|always=<0|1>
    PromptReply r;
    std::vector<std::string> f;
    size_t i = 0;
    while (i <= value.size()) {
        size_t j = value.find('|', i);
        if (j == std::string::npos) j = value.size();
        f.push_back(value.substr(i, j - i));
        if (j == value.size()) break;
        i = j + 1;
    }
    if (f.size() != 6) return r;
    const std::string head = std::to_string(id) + ".";
    if (f[0].compare(0, head.size(), head) != 0 || f[2] != "answer") return r;
    if (f[4] == "allow") {
        if (f[1] != nonce) return r;   // an allow must carry the nonce
        r.answered = true;
        r.allow = true;
        r.always = f[5] == "always=1";
    } else if (f[4] == "deny") {
        r.answered = true;
    }
    return r;
}

void setHooksForTest(Hooks h) { hooks() = std::move(h); }

namespace {

constexpr const char kReplyKey[] = "sys.gammaos.prompt.reply";
constexpr const char kReqKey[] = "sys.gammaos.prompt.req";
constexpr int kTimerWifi = 1;

class DebugModule : public Module {
 public:
    const char* name() const override { return "Debug"; }

    void declare(Declarations& d) override {
        d.verb("debug:")
            .watch(kUsbDebugKey)
            .watch(kSshEnabledKey)
            .watch(kReplyKey);
    }

    bool start(Context& ctx) override {
        evaluate(ctx);
        ctx.setTimerIn(kTimerWifi, 5000);
        return true;
    }

    void stop(Context& ctx) override {
        if (sshRunning_) runSsh(ctx, "stop");
        sshRunning_ = false;
        ctx.store().set(kTrustedNowKey, "0");
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        if (r.name == "debug:" && r.arg == "password-set")
            return credentialNow(ctx) ? "ok" : "error:no";
        if (r.name == "debug:" && r.arg == "password-changed") {
            runSsh(ctx, "password");
            evaluate(ctx);
            return "ok";
        }
        return "error:not handled";
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string&) override {
        if (key == kReplyKey) promptReply(ctx);
        else evaluate(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id != kTimerWifi) return;
        evaluate(ctx);
        ctx.setTimerIn(kTimerWifi, 5000);
    }

 private:
    bool credentialNow(Context& ctx) {
        const Hooks& h = hooks();
        std::string hash, keys;
        if (h.hashText) hash = h.hashText();
        else readFile(ctx.path("/storage/.config/thimsy/ssh/root.hash"), &hash);
        if (h.authorizedKeys) keys = h.authorizedKeys();
        else readFile(ctx.path("/root/.ssh/authorized_keys"), &keys);
        return credentialSet(hash, keys);
    }

    int runSsh(Context& ctx, const std::string& action) {
        if (hooks().runSsh) return hooks().runSsh(action);
        SpawnSpec s;
        s.argv = {ctx.tool("/etc/init.d/deferred/D50ssh"), action};
        return runWait(s, 10000);
    }

    bool devImage(Context& ctx) {
        std::string text;
        return readFile(ctx.path("/usr/share/thimsy/build.props"), &text) &&
               text.find("ro.thimsy.build.type=dev") != std::string::npos;
    }

    void evaluate(Context& ctx) {
        const bool usb = ctx.store().get(kUsbDebugKey) == "1";
        bool wifi = ctx.store().get(kSshEnabledKey) == "1";
        // Dev images keep D50ssh's existing default (SSH on, OA-3): the
        // credential rule governs the two switches, not the dev default, and
        // the module must not clear a switch the user never set. On a dev
        // image with no credential, leave D50ssh to its boot start and only
        // publish the gate state.
        if (devImage(ctx) && !credentialNow(ctx)) {
            ctx.store().set(kTrustedNowKey, "1");
            return;
        }
        // The credential rule's backstop: Nano refuses the toggle, but a key set
        // any other way must not start SSH on the public default password.
        if ((usb || wifi) && !credentialNow(ctx)) {
            ctx.log("debugging on with no password or key of the user's own: refusing");
            if (usb) ctx.store().set(kUsbDebugKey, "0");
            if (wifi) ctx.store().set(kSshEnabledKey, "0");
            wifi = false;
            if (sshRunning_) { runSsh(ctx, "stop"); sshRunning_ = false; }
            ctx.store().set(kTrustedNowKey, "0");
            return;
        }
        bool trustedNow = false;
        if (wifi) trustedNow = wifiGate(ctx, &wifi);
        else { askedBssid_.clear(); allowedBssid_.clear(); }
        ctx.store().set(kTrustedNowKey, trustedNow ? "1" : "0");
        const bool want = usb || wifi;
        if (want && !sshRunning_) sshRunning_ = runSsh(ctx, "start") == 0;
        if (!want && sshRunning_) { runSsh(ctx, "stop"); sshRunning_ = false; }
    }

    // True when the joined network may use SSH now; *wifi is cleared (and the
    // key with it) when the network is left, as Android turns it off.
    bool wifiGate(Context& ctx, bool* wifi) {
        std::pair<std::string, std::string> now;
        if (hooks().wifiNow) now = hooks().wifiNow();
        else now = wifiFromWpa(ctx);
        if (now.second.empty()) {
            if (!askedBssid_.empty() || !allowedBssid_.empty()) {
                ctx.log("left the Wi-Fi network: Wireless Debugging off");
                ctx.store().set(kSshEnabledKey, "0");
                *wifi = false;
                askedBssid_.clear();
                allowedBssid_.clear();
            }
            return false;
        }
        if (allowedBssid_ == now.second) return true;
        if (trustedContains(ctx.store().get(kTrustedKey), now.second)) {
            allowedBssid_ = now.second;
            return true;
        }
        if (askedBssid_ != now.second) ask(ctx, now.first, now.second);
        return false;
    }

    void ask(Context& ctx, const std::string& ssid, const std::string& bssid) {
        askedBssid_ = bssid;
        if (promptId_ == 0) promptId_ = (long long)(ctx.now() / 1000) + 1;
        promptId_ = promptId_ + 1;
        // A fresh random nonce per question: an allow reply must carry it.
        unsigned char raw[8] = {};
        FILE* ur = fopen("/dev/urandom", "rb");
        if (ur) { (void)fread(raw, 1, sizeof raw, ur); fclose(ur); }
        char nb[17];
        snprintf(nb, sizeof nb, "%02x%02x%02x%02x%02x%02x%02x%02x", raw[0], raw[1], raw[2],
                 raw[3], raw[4], raw[5], raw[6], raw[7]);
        nonce_ = nb;
        const std::string dir = ctx.path(kPromptDir);
        std::string err;
        if (!makeDirs(dir, 0755) ||
            !writeFileAtomic(dir + "/current.json", promptRequestJson(promptId_, nonce_, ssid, bssid),
                             AtomicWriteOptions{0644, false}, &err)) {
            ctx.log("cannot ask about the Wi-Fi network: " + err);
            return;
        }
        ctx.store().set(kReqKey, std::to_string(promptId_) + ".1");
        ctx.log("asking about Wireless Debugging on " + ssid + " (" + bssid + ")");
    }

    void promptReply(Context& ctx) {
        if (askedBssid_.empty()) return;
        const PromptReply r = parsePromptReply(ctx.store().get(kReplyKey), promptId_, nonce_);
        if (!r.answered) return;
        const std::string bssid = askedBssid_;
        askedBssid_.clear();
        if (r.allow) {
            if (r.always)
                ctx.store().set(kTrustedKey, trustedAdd(ctx.store().get(kTrustedKey), bssid));
            allowedBssid_ = bssid;
            ctx.log(std::string("Wireless Debugging allowed on ") + bssid + (r.always ? " (always)" : ""));
        } else {
            ctx.log("Wireless Debugging denied on " + bssid + ": turning it off");
            ctx.store().set(kSshEnabledKey, "0");
        }
        evaluate(ctx);
    }

    std::pair<std::string, std::string> wifiFromWpa(Context& ctx);
    bool sshRunning_ = false;
    std::string askedBssid_, allowedBssid_, nonce_;
    long long promptId_ = 0;
};


// The joined network from wpa_supplicant's control socket (D30net's
// /run/wpa_supplicant/<iface>): STATUS answers ssid= and bssid= lines.
std::pair<std::string, std::string> DebugModule::wifiFromWpa(Context& ctx) {
    const std::string dir = ctx.path("/run/wpa_supplicant");
    DIR* d = opendir(dir.c_str());
    if (!d) return {};
    std::string iface;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] != '.') { iface = e->d_name; break; }
    }
    closedir(d);
    if (iface.empty()) return {};
    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return {};
    sockaddr_un local{};
    local.sun_family = AF_UNIX;
    snprintf(local.sun_path, sizeof local.sun_path, "/tmp/thimsy-debug-%ld", (long)getpid());
    unlink(local.sun_path);
    std::pair<std::string, std::string> out;
    if (bind(fd, (sockaddr*)&local, sizeof local) == 0) {
        sockaddr_un remote{};
        remote.sun_family = AF_UNIX;
        snprintf(remote.sun_path, sizeof remote.sun_path, "%s", (dir + "/" + iface).c_str());
        timeval tv{1, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        if (sendto(fd, "STATUS", 6, 0, (sockaddr*)&remote, sizeof remote) == 6) {
            char buf[4096];
            const ssize_t n = recv(fd, buf, sizeof buf - 1, 0);
            if (n > 0) {
                buf[n] = 0;
                const std::string text(buf);
                for (size_t i = 0; i < text.size();) {
                    size_t j = text.find('\n', i);
                    if (j == std::string::npos) j = text.size();
                    const std::string line = text.substr(i, j - i);
                    if (line.rfind("ssid=", 0) == 0) out.first = line.substr(5);
                    if (line.rfind("bssid=", 0) == 0) out.second = line.substr(6);
                    if (line == "wpa_state=COMPLETED") { /* joined */ }
                    i = j + 1;
                }
                if (text.find("wpa_state=COMPLETED") == std::string::npos) out = {};
            }
        }
    }
    close(fd);
    unlink(local.sun_path);
    return out;
}

}  // namespace
}  // namespace debug

std::unique_ptr<Module> makeDebugModule() { return std::unique_ptr<Module>(new debug::DebugModule()); }

}  // namespace session
}  // namespace thimsy
