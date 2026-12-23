// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The GameStore module (GameStore.h).
#include "modules/GameStore.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "io/Sysfs.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"

namespace thimsy {
namespace session {
namespace gamestore {

namespace {

// What the programs inside a game read, and nothing that names an account, a network or a request.
// A prefix ends in '.'.
const char* const kShown[] = {
    // libthimsy-shade's store (ts_store_key_kept) and the plane hook's refresh rate.
    "persist.gammaos.shader.", "sys.thimsy.shader.", "persist.gammaos.bfi.enable", "persist.gammaos.bfi.mode",
    "persist.gammaos.bfi.black_floor", "persist.gammaos.refresh.lock", "persist.gammaos.refresh.rate",
    "sys.gammaos.nano.launch_app", "sys.gammaos.nano.app_launched",
    // libthimsy-audioroute (the card, Bluetooth) and thimsy-eq (EqProps.h).
    "sys.thimsy.audio.card", "sys.thimsy.audio.a2dp", "sys.thimsy.audio.headphones",
};
// thimsy-eq's families (EqProps.cpp): each of these and a '.', then the setting's own name.
const char* const kShownFamilies[] = {"persist.sys.gammaeq", "persist.sys.spk"};

bool isPersist(std::string_view key) { return key.compare(0, 8, "persist.") == 0; }

}  // namespace

bool shown(std::string_view key) {
    for (const char* k : kShown) {
        if (keyPatternMatches(k, key)) return true;
    }
    for (std::string_view f : kShownFamilies) {
        if (key.size() > f.size() + 1 && key[f.size()] == '.' && key.compare(0, f.size(), f) == 0) return true;
    }
    return false;
}

std::string persistText(const std::map<std::string, std::string>& keys) {
    std::string out;
    for (const auto& kv : keys) {
        if (isPersist(kv.first)) out += kv.first + "=" + escapeValue(kv.second) + "\n";
    }
    return out;
}

namespace {

constexpr int kTimerPersist = 1;

class GameStoreModule : public Module {
 public:
    const char* name() const override { return "GameStore"; }

    void declare(Declarations& d) override {
        for (const char* k : kShown) d.watch(k);
        for (const char* f : kShownFamilies) d.watch(std::string(f) + ".");
    }

    bool start(Context& ctx) override {
        // Readable by all whatever the session's umask; ro/ because ConfigStore::open makes a
        // missing one, which a game could not.
        for (const char* dir : {kDir, kRunDir, "/run/thimsy/game/props/ro"}) {
            const std::string path = ctx.path(dir);
            if (!makeDirs(path) || chmod(path.c_str(), 0755) != 0) {
                ctx.log("cannot make " + path + ": " + strerror(errno) + "; games read the default settings");
                return false;
            }
        }
        publish(ctx);
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (isPersist(key)) {
            // One change of a preset is many keys: written once, after the last of them.
            ctx.setTimer(kTimerPersist, ctx.now());
        } else {
            putRun(ctx, key, value);
        }
    }

    void onTimer(Context& ctx, int) override { publishPersist(ctx, wanted(ctx)); }

    // A launch is being prepared: its programs read these before any later change is told.
    void gameEnvironment(Context& ctx, const GameInfo&, Env& env) override {
        publish(ctx);
        env.set("THIMSY_RUN_DIR", ctx.path(kRunDir));
        env.set("THIMSY_PERSIST_FILE", ctx.path(kPersistFile));
    }

 private:
    static std::map<std::string, std::string> wanted(Context& ctx) {
        std::map<std::string, std::string> out;
        for (auto& kv : ctx.store().list()) {
            if (shown(kv.first)) out.insert(kv);
        }
        return out;
    }

    void publish(Context& ctx) {
        const std::map<std::string, std::string> now = wanted(ctx);
        std::map<std::string, std::string> gone = run_;
        for (const auto& kv : now) {
            if (isPersist(kv.first)) continue;
            gone.erase(kv.first);
            putRun(ctx, kv.first, kv.second);
        }
        for (const auto& kv : gone) putRun(ctx, kv.first, "");
        publishPersist(ctx, now);
    }

    void publishPersist(Context& ctx, const std::map<std::string, std::string>& now) {
        ctx.cancelTimer(kTimerPersist);
        const std::string text = persistText(now);
        if (written_ && text == persist_) return;
        if (!write(ctx, kPersistFile, text)) return;
        persist_ = text;
        written_ = true;
    }

    void putRun(Context& ctx, const std::string& key, const std::string& value) {
        const auto it = run_.find(key);
        if (value.empty()) {
            if (it == run_.end()) return;
            unlink(ctx.path(std::string(kRunDir) + "/" + key).c_str());
            run_.erase(it);
            return;
        }
        if (it != run_.end() && it->second == value) return;
        if (write(ctx, std::string(kRunDir) + "/" + key, value)) run_[key] = value;
    }

    bool write(Context& ctx, const std::string& abs, const std::string& text) {
        AtomicWriteOptions o;   // 0644: readable by all
        o.durable = false;
        std::string err;
        if (writeFileAtomic(ctx.path(abs), text, o, &err)) return true;
        ctx.log("cannot write " + abs + ": " + err);
        return false;
    }

    std::map<std::string, std::string> run_;   // what is in kRunDir
    std::string persist_;                      // what is in kPersistFile
    bool written_ = false;
};

}  // namespace
}  // namespace gamestore

std::unique_ptr<Module> makeGameStoreModule() {
    return std::unique_ptr<Module>(new gamestore::GameStoreModule());
}

}  // namespace session
}  // namespace thimsy
