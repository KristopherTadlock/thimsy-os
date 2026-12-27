// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/ShaderPreload.h"

#include <string>
#include <vector>

#include "io/Sysfs.h"

namespace thimsy {
namespace session {
namespace shaderpreload {

namespace {

constexpr std::string_view kHookName = "libthimsy-plane.so";

const char* const kRotations[] = {"0", "90", "180", "270"};

// The definition asks Thimsy's SDL for the turn (its rotation mode, from launch.json).
bool sdlTurns(const GameInfo& game) {
    const auto it = game.extra.find("rotation_mode");
    return it != game.extra.end() && it->second == "sdl";
}

}  // namespace

const char* toString(HookMode m) {
    switch (m) {
        case HookMode::Linked: return "linked";
        case HookMode::Preload: return "preload";
        case HookMode::None: return "none";
    }
    return "none";
}

HookMode hookMode(const GameInfo& game) {
    // "off" is the definition's "hook: none" (Launch's gameInfoOf); it wins over anything else.
    if (game.hook == "off") return HookMode::None;
    const auto it = game.extra.find("hook");
    if (it != game.extra.end()) {
        if (it->second == "linked") return HookMode::Linked;
        if (it->second == "preload") return HookMode::Preload;
        if (it->second == "none") return HookMode::None;
    }
    return game.kind == "retroarch" ? HookMode::Linked : HookMode::Preload;
}

const char* hookLibFor(const std::string& abi) { return abi == "armhf" ? kHookLib32 : kHookLib; }

bool isHookLib(std::string_view entry) {
    if (entry.size() < kHookName.size()) return false;
    if (entry.compare(entry.size() - kHookName.size(), kHookName.size(), kHookName) != 0) return false;
    return entry.size() == kHookName.size() || entry[entry.size() - kHookName.size() - 1] == '/';
}

Plan plan(const GameInfo& game, bool safeMode, const std::function<bool(const std::string&)>& exists) {
    Plan p;
    // A Wayland launch (O7's stage) gets none of overlay.md 4.2's variables.
    if (game.display == "wayland") {
        p.why = "wayland launch";
        return p;
    }
    // Safe mode and "hook: none" also turn off a copy the program links (CU-SDL-PATCH-13).
    p.hookOff = safeMode;
    switch (hookMode(game)) {
        case HookMode::None:
            p.why = "hook off";
            p.hookOff = true;
            p.rotation = sdlTurns(game);
            return p;
        case HookMode::Linked:
            p.why = "hook linked into the program";
            p.runs = !safeMode;
            p.rotation = true;
            return p;
        case HookMode::Preload:
            break;
    }
    // With the hook or without it: SDL, or the program itself, turns the picture by it.
    p.rotation = true;
    if (safeMode) {
        p.why = "safe mode";
        return p;
    }
    const std::string lib = hookLibFor(game.abi);
    if (!exists || !exists(lib)) {
        p.why = "not installed: " + lib;
        return p;
    }
    p.preload = lib;
    p.why = "preload";
    p.runs = true;
    return p;
}

std::string withHook(const std::string& ldPreload, const std::string& keep) {
    std::vector<std::string> out;
    bool kept = false;
    size_t i = 0;
    while (i <= ldPreload.size()) {
        size_t j = ldPreload.find_first_of(": ", i);
        if (j == std::string::npos) j = ldPreload.size();
        std::string entry = ldPreload.substr(i, j - i);
        i = j + 1;
        if (entry.empty()) continue;
        if (isHookLib(entry)) {
            // One copy, the right one, where it already was (Thimsy's SDL2 stays ahead of it).
            if (keep.empty() || entry != keep || kept) continue;
            kept = true;
        }
        out.push_back(std::move(entry));
    }
    if (!keep.empty() && !kept) out.push_back(keep);
    std::string joined;
    for (const std::string& e : out) {
        if (!joined.empty()) joined += ':';
        joined += e;
    }
    return joined;
}

std::string rotationOf(const GameInfo& game) {
    const auto it = game.extra.find("rotation");
    if (it == game.extra.end()) return {};
    for (const char* r : kRotations) {
        if (it->second == r) return it->second;
    }
    return {};
}

void contribute(const GameInfo& game, const Plan& p, Env* env) {
    const std::string cur = env->get(kPreloadVar);
    const std::string next = withHook(cur, p.preload);
    if (next.empty()) {
        env->unset(kPreloadVar);
    } else if (next != cur || !env->has(kPreloadVar)) {
        env->set(kPreloadVar, next);
    }
    if (p.rotation) {
        const std::string r = rotationOf(game);
        if (!r.empty()) env->set(kRotationVar, r);
    }
    if (p.hookOff) env->set(kHookVar, "none");
}

}  // namespace shaderpreload

namespace {

using namespace shaderpreload;

class ShaderPreloadModule : public Module {
 public:
    const char* name() const override { return "ShaderPreload"; }

    // Says once what the image has; nothing to start.
    bool start(Context& ctx) override {
        const Sysfs& fs = ctx.sysfs();
        ctx.log(std::string("hook ") + kHookLib + (fs.exists(kHookLib) ? "" : " (not installed)") +
                ", armhf copy " + kHookLib32 + (fs.exists(kHookLib32) ? "" : " (not installed)"));
        return true;
    }

    // Once per launch: one store read and one stat.
    void gameEnvironment(Context& ctx, const GameInfo& game, Env& env) override {
        const bool safeMode = ctx.store().get(kKeySafeMode) == "1";
        const Sysfs& fs = ctx.sysfs();
        const Plan p = plan(game, safeMode, [&fs](const std::string& path) { return fs.exists(path); });
        contribute(game, p, &env);
        const std::string who = (game.definition.empty() ? std::string("a game") : game.definition) + " (" +
                                (game.abi.empty() ? std::string("aarch64") : game.abi) + ")";
        ctx.log(who + ": " + (p.preload.empty() ? "no hook preload: " + p.why : "LD_PRELOAD " + p.preload));
    }
};

}  // namespace

std::unique_ptr<Module> makeShaderPreloadModule() { return std::unique_ptr<Module>(new ShaderPreloadModule()); }

}  // namespace session
}  // namespace thimsy
