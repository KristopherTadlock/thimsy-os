// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/SystemName.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <string>

#include "io/Proc.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {

namespace systemname {

namespace {

bool blank(const std::string& s) { return s.find_first_not_of(" \t") == std::string::npos; }

}  // namespace

std::string displayName(const std::string& stored, const std::string& model) {
    if (!blank(stored)) return stored;
    if (!blank(model)) return model;
    return "Thimsy";
}

std::string hostnameFor(const std::string& name) {
    std::string out;
    bool gap = false;
    for (char c : name) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u >= 'A' && u <= 'Z') u = static_cast<unsigned char>(u - 'A' + 'a');
        if ((u >= 'a' && u <= 'z') || (u >= '0' && u <= '9')) {
            if (gap && !out.empty()) {
                if (out.size() + 2 > 63) break;   // no room for '-' and a character
                out += '-';
            }
            gap = false;
            out += static_cast<char>(u);
            if (out.size() >= 63) break;
        } else {
            gap = true;
        }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? std::string("thimsy") : out;
}

std::string bluetoothAlias(const std::string& name) {
    std::string out;
    for (char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7f) continue;
        out += c;
    }
    if (out.size() <= 248) return out;
    size_t cut = 248;
    // Back to the first byte of a character (a continuation byte is 10xxxxxx).
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
    out.resize(cut);
    return out;
}

}  // namespace systemname

namespace {

using namespace systemname;

constexpr const char* kToolsLog = "/run/thimsy/log/session-tools.log";
constexpr int kRetryTimer = 1;

std::string firstLine(const std::string& path) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return "";
    char buf[64];
    const bool ok = fgets(buf, sizeof buf, f) != nullptr;
    fclose(f);
    if (!ok) return "";
    std::string s = buf;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

class SystemNameModule : public Module {
 public:
    const char* name() const override { return "SystemName"; }

    void declare(Declarations& d) override { d.watch(kNameKey).watch(kBtEnabled).watch(kAgentReady); }

    bool start(Context& ctx) override {
        apply(ctx);
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key == kNameKey) {
            apply(ctx);
        } else if ((key == kBtEnabled || key == kAgentReady) && value == "1") {
            askBluetooth(ctx);
        }
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kRetryTimer) runAlias(ctx);
    }

 private:
    void apply(Context& ctx) {
        name_ = displayName(ctx.store().get(kNameKey), ctx.store().get(kModelKey));
        ctx.store().set(kResolvedKey, name_);
        setHostname(ctx, hostnameFor(name_));
        askBluetooth(ctx);
    }

    void setHostname(Context& ctx, const std::string& host) {
        if (host == host_) return;
        std::string err;
        bool ok;
        if (ctx.fakeHw()) {
            makeDirs(ctx.path("/run/fake-hw"));
            AtomicWriteOptions o;
            o.durable = false;
            ok = writeFileAtomic(ctx.path(kFakeHostname), host + "\n", o, &err);
        } else {
            ok = sethostname(host.data(), host.size()) == 0;
            if (!ok) err = strerror(errno);
        }
        if (ok) {
            host_ = host;
            ctx.log("host name " + host);
        } else {
            ctx.log("host name " + host + " not set: " + err);
        }
    }

    // As D35bluetooth's own test: the device has Bluetooth, the switch is on, and bluetoothd runs.
    bool bluetoothRuns(Context& ctx) const {
        if (ctx.store().get(kHasBluetooth) != "true" || ctx.store().get(kBtEnabled) != "1") return false;
        const pid_t pid = readPidFile(ctx.path(kBluetoothdPid));
        if (pid <= 0) return false;
        return firstLine(ctx.path("/proc/" + std::to_string(pid) + "/comm")) == "bluetoothd";
    }

    // A new round of tries for the newest name.
    void askBluetooth(Context& ctx) {
        tries_ = 0;
        ctx.cancelTimer(kRetryTimer);
        if (running_) {
            again_ = true;
            return;
        }
        runAlias(ctx);
    }

    void runAlias(Context& ctx) {
        if (!bluetoothRuns(ctx)) return;   // the next switch-on or agent start asks again
        const std::string alias = bluetoothAlias(name_);
        SpawnSpec s;
        s.argv = {ctx.tool("bluetoothctl"), "--timeout", "5", "system-alias", alias};
        const std::string root = ctx.path("");
        if (!root.empty()) s.env.push_back("THIMSY_ROOT=" + root);
        s.logFile = ctx.path(kToolsLog);
        running_ = true;
        again_ = false;
        ++tries_;
        const pid_t pid = ctx.spawn(s, [this, &ctx, alias](pid_t, int status) {
            running_ = false;
            const int code = exitCodeOf(status);
            if (again_) {
                askBluetooth(ctx);
            } else if (code == 0) {
                ctx.log("Bluetooth name " + alias);
            } else if (code == 127) {
                ctx.log("Bluetooth name not set: no bluetoothctl");
            } else if (tries_ < kTries) {
                ctx.setTimerIn(kRetryTimer, kRetryMs);
            } else {
                ctx.log("Bluetooth name not set: bluetoothctl exit " + std::to_string(code));
            }
        });
        if (pid < 0) {
            running_ = false;
            ctx.log("could not run bluetoothctl");
        }
    }

    std::string name_;
    std::string host_;   // the host name last set
    bool running_ = false;
    bool again_ = false;
    int tries_ = 0;
};

}  // namespace

std::unique_ptr<Module> makeSystemNameModule() { return std::unique_ptr<Module>(new SystemNameModule()); }

}  // namespace session
}  // namespace thimsy
