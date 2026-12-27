// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The ShaderPreload module: the plane hook (libthimsy-plane) in each game that Thimsy did not build
// (SHADER-PKG; docs/linux/overlay.md 4.2, docs/linux/global-shaders.md 3 and 12; linux/docs/
// session.md, "Modules"). The hook runs the global shaders, and later Nano's menu plane, inside the
// game's own process, so it must be in every game:
//
//   - linked: Thimsy's SDL2 and SDL3 and RetroArch's drm_ctx carry the hook already. Nothing is
//     preloaded (a second copy would interpose twice);
//   - preload: every other game gets the hook copy of its ABI in LD_PRELOAD,
//     /usr/lib/thimsy/libthimsy-plane.so (aarch64) or /usr/lib32/thimsy/libthimsy-plane.so (armhf,
//     32-bit ports), only when that file is installed;
//   - none (a definition's "hook: none", which reaches modules as GameInfo::hook "off"): no hook.
//
// It is the game environment's one owner of the hook's LD_PRELOAD entry. Modules contribute in name
// order and this one sorts after Launch, so it sees what Launch added and leaves exactly one copy,
// the right ABI's, or none: SESSION-LAUNCH's Launch module also adds the hook for "hook: preload"
// (written in parallel; DECISIONS.md CU-SHADER-PKG-3). Other LD_PRELOAD entries (Thimsy's SDL2
// for "sdl: preload", which goes ahead of the hook) keep their order.
//
// Never through /etc/ld.so.preload: that would put the hook into every program of the image, the
// session and Nano included (CU-SHADER-PKG-2).
//
// Safe mode (S-26b): while sys.thimsy.safe_mode is "1" (REG-SESSION's shared key; SESSION-SYS's
// SafeMode writes it for one boot) no game gets the hook through LD_PRELOAD, and a copy another
// module added is taken out. The linked copies stay in those programs, but THIMSY_HOOK=none tells
// a program that honours it (Thimsy's SDL, through the hook's thimsy_plane_ready) to leave its
// copy unused. The definition's "hook: none" sets it too (SDL-PATCH, DECISIONS.md CU-SDL-PATCH-13).
// RetroArch's linked drm_ctx is RA-PATCH's to match.
//
// It also passes THIMSY_PANEL_ROTATION, the launch's rotation in degrees (overlay.md 4.4's
// --rotation, global-shaders.md 4.2), when the launch names it (GameInfo::extra "rotation"). The hook
// turns it into the panel's clockwise turn itself (libthimsy-plane's tp_panel_rotation). Nothing is
// guessed when the launch does not name it: the hook then reads 0, as it does today (CU-SHADER-PKG-4).
// The hook is not its only reader: Thimsy's SDL, the browser's cog-start and joey64-run turn the
// picture by it with no hook at all. So a game whose hook is left out (safe mode, no copy for its ABI)
// gets it too, or it would lie on its side on a panel mounted turned. With "hook: none" only a
// definition that asks SDL for the turn (rotation mode "sdl") gets it.
//
// Cost: everything here runs once per launch, on the session's thread (a stat of the hook file and
// one store read). Nothing runs per frame, and a game with the shader off pays only the hook's
// pass-through (libthimsy-plane/README.md).
//
// MIT, like the rest of the session (I5): the hook mode and the ABI are read as launch data; no Nano
// code is used.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "core/Module.h"

namespace thimsy {
namespace session {

std::unique_ptr<Module> makeShaderPreloadModule();

namespace shaderpreload {

// The hook's two copies (libthimsy-plane's package, linux/package/libthimsy-plane). The aarch64
// copy is in every image; the armhf copy only once the image carries an armhf userland for 32-bit
// ports (BR2_PACKAGE_LIBTHIMSY_PLANE_ARMHF; TODO.md, "SHADER-PKG"). SESSION-LAUNCH's
// launch::kHookLib and kHookLib32 name the same two paths.
constexpr const char* kHookLib = "/usr/lib/thimsy/libthimsy-plane.so";
constexpr const char* kHookLib32 = "/usr/lib32/thimsy/libthimsy-plane.so";
// REG-SESSION's shared runtime key (session.md, "Shared runtime keys").
constexpr const char* kKeySafeMode = "sys.thimsy.safe_mode";
constexpr const char* kPreloadVar = "LD_PRELOAD";
constexpr const char* kRotationVar = "THIMSY_PANEL_ROTATION";
// "none" for a launch whose hook is off ("hook: none") or in safe mode: a program that links the
// hook leaves it unused (libthimsy-plane's thimsy_plane_ready).
constexpr const char* kHookVar = "THIMSY_HOOK";

enum class HookMode { Linked, Preload, None };
const char* toString(HookMode m);

// The launch's hook mode: launch.json's "hook" field when the launch passes it on (Launch puts the
// raw mode in GameInfo::extra["hook"]); else GameInfo::hook "off" is None, and "on" is Linked for
// a RetroArch launch and Preload for the rest (Launch's own default, session.md "Launches").
HookMode hookMode(const GameInfo& game);

// The hook copy for a program's ABI: kHookLib32 for "armhf", kHookLib otherwise ("aarch64", or ""
// when the launch does not say: the image's own ABI).
const char* hookLibFor(const std::string& abi);

// True for an LD_PRELOAD entry that names the hook: a file called libthimsy-plane.so, at either path
// above or anywhere else (so safe mode takes out a copy from an unexpected place too).
bool isHookLib(std::string_view entry);

// What one launch gets.
struct Plan {
    std::string preload;   // the hook copy that belongs in LD_PRELOAD; "" for none
    std::string why;       // for the log: "preload", "linked", "hook off", "safe mode", ...
    bool runs = false;     // whether the hook runs in the game (DualScreen's leases need it)
    bool rotation = false; // pass THIMSY_PANEL_ROTATION: something in the game turns the picture by it
    bool hookOff = false;  // THIMSY_HOOK=none: "hook: none" or safe mode (linked copies unused)
};

// The decision for a launch. exists(path) says whether a file is installed (the session's root
// under --fake-hw).
Plan plan(const GameInfo& game, bool safeMode, const std::function<bool(const std::string&)>& exists);

// ldPreload with every copy of the hook taken out but keep, and keep appended when it is not there
// yet ("" keeps none). Entries are split on ':' and ' ', as ld.so splits them; empty entries are
// dropped and the rest keep their order, joined by ':'.
std::string withHook(const std::string& ldPreload, const std::string& keep);

// The launch's rotation for THIMSY_PANEL_ROTATION: GameInfo::extra["rotation"] when it is 0, 90,
// 180 or 270; "" otherwise.
std::string rotationOf(const GameInfo& game);

// Puts the plan into a game's environment: LD_PRELOAD rewritten by withHook (removed when that
// leaves it empty), THIMSY_PANEL_ROTATION when the plan passes it and the launch names a rotation,
// and THIMSY_HOOK=none when the plan turns the hook off.
void contribute(const GameInfo& game, const Plan& p, Env* env);

}  // namespace shaderpreload
}  // namespace session
}  // namespace thimsy
