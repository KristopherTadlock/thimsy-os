// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! ShaderPreload: the plane hook (libthimsy-plane) in each game that Thimsy did not build (SHADER-PKG;
//! docs/linux/overlay.md 4.2, docs/linux/global-shaders.md 3 and 12; linux/docs/session.md, "Modules"). The hook runs
//! the global shaders, and later Nano's menu plane, inside the game's own process, so it must be in every game:
//!
//!   - linked: Thimsy's SDL2 and SDL3 and RetroArch's drm_ctx carry the hook already. Nothing is preloaded (a second
//!     copy would interpose twice);
//!   - preload: every other game gets the hook copy of its ABI in LD_PRELOAD ([`HOOK_LIB`], or [`HOOK_LIB_32`] for
//!     armhf, 32-bit ports), only when that file is installed;
//!   - none (a definition's "hook: none", which reaches modules as GameInfo::hook "off"): no hook.
//!
//! It is the game environment's one owner of the hook's LD_PRELOAD entry. Modules contribute in the order of their
//! names and this one sorts after Launch, so it sees what Launch added and leaves exactly one copy, the right ABI's, or
//! none: the Launch module also adds the hook for "hook: preload" (DECISIONS.md CU-SHADER-PKG-3). Other LD_PRELOAD
//! entries (Thimsy's SDL2 for "sdl: preload", which goes ahead of the hook) keep their order.
//!
//! Never through /etc/ld.so.preload: that would put the hook into every program of the image, the session and Nano
//! included (CU-SHADER-PKG-2).
//!
//! Safe mode (S-26b): while sys.thimsy.safe_mode is "1" (the SafeMode module writes it for one boot) no game gets the
//! hook through LD_PRELOAD, and a copy another module added is taken out. The linked copies stay in those programs, but
//! THIMSY_HOOK=none tells a program that honours it (Thimsy's SDL, through the hook's thimsy_plane_ready) to leave its
//! copy unused. The definition's "hook: none" sets it too (SDL-PATCH, DECISIONS.md CU-SDL-PATCH-13). RetroArch's linked
//! drm_ctx is RA-PATCH's to match.
//!
//! It also passes THIMSY_PANEL_ROTATION, the launch's rotation in degrees (overlay.md 4.4's --rotation,
//! global-shaders.md 4.2), when the launch names it (`extra["rotation"]`). The hook turns it into the panel's clockwise
//! turn itself (libthimsy-plane's tp_panel_rotation). Nothing is guessed when the launch does not name it: the hook
//! then reads 0, as it does today (CU-SHADER-PKG-4). The hook is not its only reader: Thimsy's SDL, the browser's
//! cog-start and joey64-run turn the picture by it with no hook at all. So a game whose hook is left out (safe mode, no
//! copy for its ABI) gets it too, or it would lie on its side on a panel mounted turned. With "hook: none" only a
//! definition that asks SDL for the turn (rotation mode "sdl") gets it.
//!
//! Cost: everything here runs once per launch, on the session's thread (a stat of the hook file and one store read).
//! Nothing runs per frame, and a game with the shader off pays only the hook's pass-through
//! (libthimsy-plane/README.md).
//!
//! The hook mode and the ABI are read as launch data (I5: no code from Nano).

use thimsy_base::show;

use crate::core::module::{Context, Env, GameInfo, Module};

pub fn make() -> Box<dyn Module> {
    Box::new(ShaderPreload)
}

/// The hook's two copies (libthimsy-plane's package, linux/package/libthimsy-plane). The aarch64 copy is in every
/// image; the armhf copy only once the image carries an armhf userland for 32-bit ports
/// (BR2_PACKAGE_LIBTHIMSY_PLANE_ARMHF; TODO.md, "SHADER-PKG").
pub const HOOK_LIB: &str = "/usr/lib/thimsy/libthimsy-plane.so";
pub const HOOK_LIB_32: &str = "/usr/lib32/thimsy/libthimsy-plane.so";
/// REG-SESSION's shared runtime key (session.md, "Shared runtime keys").
pub const KEY_SAFE_MODE: &str = "sys.thimsy.safe_mode";
pub const PRELOAD_VAR: &str = "LD_PRELOAD";
pub const ROTATION_VAR: &str = "THIMSY_PANEL_ROTATION";
/// "none" for a launch whose hook is off ("hook: none") or in safe mode: a program that links the hook leaves it unused
/// (libthimsy-plane's thimsy_plane_ready).
pub const HOOK_VAR: &str = "THIMSY_HOOK";
const HOOK_NAME: &[u8] = b"libthimsy-plane.so";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HookMode {
    Linked,
    Preload,
    None,
}

impl HookMode {
    /// As a definition and launch.json write it
    pub fn name(self) -> &'static str {
        match self {
            Self::Linked => "linked",
            Self::Preload => "preload",
            Self::None => "none",
        }
    }
}

/// The launch's hook mode: launch.json's "hook" field when the launch passes it on (Launch puts the raw mode in
/// `extra["hook"]`); else [`GameInfo::hook`] "off" is None, and "on" is Linked for a RetroArch launch and Preload for
/// the rest (Launch's own default, session.md "Launches").
pub fn hook_mode(game: &GameInfo) -> HookMode {
    let extra = game.extra.get(&b"hook"[..]).map(Vec::as_slice);
    match extra {
        // "off" is the definition's "hook: none"; it wins over anything else.
        _ if game.hook == b"off" => HookMode::None,
        Some(b"linked") => HookMode::Linked,
        Some(b"preload") => HookMode::Preload,
        Some(b"none") => HookMode::None,
        _ if game.kind == b"retroarch" => HookMode::Linked,
        _ => HookMode::Preload,
    }
}

/// The hook copy for a program's ABI: [`HOOK_LIB_32`] for "armhf", [`HOOK_LIB`] otherwise ("aarch64", or empty when the
/// launch does not say: the image's own ABI).
pub fn hook_lib_for(abi: &[u8]) -> &'static str {
    if abi == b"armhf" {
        HOOK_LIB_32
    } else {
        HOOK_LIB
    }
}

/// Whether an LD_PRELOAD entry names the hook: a file called libthimsy-plane.so, at either path above or anywhere else
/// (so safe mode takes out a copy from an unexpected place too).
pub fn is_hook_lib(entry: &[u8]) -> bool {
    entry.rsplit(|c| *c == b'/').next() == Some(HOOK_NAME)
}

/// What one launch gets.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Plan {
    /// The hook copy that belongs in LD_PRELOAD
    pub preload: Option<&'static str>,
    /// For the log: "preload", "hook off", "safe mode", ...
    pub why: String,
    /// Whether the hook runs in the game (DualScreen's leases need it)
    pub runs: bool,
    /// Pass THIMSY_PANEL_ROTATION: something in the game turns the picture by it
    pub rotation: bool,
    /// THIMSY_HOOK=none: "hook: none" or safe mode (linked copies unused)
    pub hook_off: bool,
}

/// The decision for a launch. `exists` says whether a file is installed (under the session's root).
pub fn plan(game: &GameInfo, safe_mode: bool, exists: impl Fn(&str) -> bool) -> Plan {
    // A Wayland launch (O7's stage) gets none of overlay.md 4.2's variables.
    if game.display == b"wayland" {
        return Plan {
            why: "wayland launch".into(),
            ..Plan::default()
        };
    }
    // Safe mode and "hook: none" also turn off a copy the program links (CU-SDL-PATCH-13). With the hook or without it,
    // SDL or the program itself turns the picture by the rotation.
    let plan = Plan {
        rotation: true,
        hook_off: safe_mode,
        ..Plan::default()
    };
    match hook_mode(game) {
        HookMode::None => Plan {
            why: "hook off".into(),
            hook_off: true,
            // The definition asks Thimsy's SDL for the turn (its rotation mode, from launch.json).
            rotation: game
                .extra
                .get(&b"rotation_mode"[..])
                .is_some_and(|mode| mode == b"sdl"),
            ..plan
        },
        HookMode::Linked => Plan {
            why: "hook linked into the program".into(),
            runs: !safe_mode,
            ..plan
        },
        HookMode::Preload if safe_mode => Plan {
            why: "safe mode".into(),
            ..plan
        },
        HookMode::Preload => {
            let lib = hook_lib_for(&game.abi);
            if exists(lib) {
                Plan {
                    why: "preload".into(),
                    preload: Some(lib),
                    runs: true,
                    ..plan
                }
            } else {
                Plan {
                    why: format!("not installed: {lib}"),
                    ..plan
                }
            }
        }
    }
}

/// An LD_PRELOAD with every copy of the hook taken out but `keep`, and `keep` at the end when it is not there yet. The
/// entries are split on ':' and ' ', as ld.so splits them; empty ones are dropped and the rest keep their order, joined
/// by ':'.
pub fn with_hook(preload: &[u8], keep: Option<&str>) -> Vec<u8> {
    let keep = keep.map(str::as_bytes);
    let mut kept = false;
    let entries = preload.split(|c| matches!(c, b':' | b' '));
    let mut out: Vec<&[u8]> = entries
        .filter(|entry| !entry.is_empty())
        // One copy, the right one, where it already was (Thimsy's SDL2 stays ahead of it).
        .filter(|entry| {
            !is_hook_lib(entry) || (keep == Some(entry) && !std::mem::replace(&mut kept, true))
        })
        .collect();
    if !kept {
        out.extend(keep);
    }
    out.join(&b':')
}

/// The launch's rotation for THIMSY_PANEL_ROTATION: `extra["rotation"]` when it is 0, 90, 180 or 270.
pub fn rotation_of(game: &GameInfo) -> Option<&[u8]> {
    let rotation = game.extra.get(&b"rotation"[..])?.as_slice();
    matches!(rotation, b"0" | b"90" | b"180" | b"270").then_some(rotation)
}

/// Puts the plan into a game's environment: LD_PRELOAD rewritten by [`with_hook`] (removed when that leaves it empty),
/// THIMSY_PANEL_ROTATION when the plan passes it and the launch names a rotation, and THIMSY_HOOK=none when the plan
/// turns the hook off.
pub fn contribute(game: &GameInfo, plan: &Plan, env: &mut Env) {
    let preload = with_hook(env.get(PRELOAD_VAR), plan.preload);
    if preload.is_empty() {
        env.unset(PRELOAD_VAR);
    } else {
        env.set(PRELOAD_VAR, preload);
    }
    if let Some(rotation) = rotation_of(game).filter(|_| plan.rotation) {
        env.set(ROTATION_VAR, rotation);
    }
    if plan.hook_off {
        env.set(HOOK_VAR, "none");
    }
}

struct ShaderPreload;

impl Module for ShaderPreload {
    fn name(&self) -> &'static str {
        "ShaderPreload"
    }

    /// Says once what the image has; nothing to start.
    fn start(&mut self, ctx: &Context) -> bool {
        let missing = |lib| match ctx.sysfs().exists(lib) {
            true => "",
            false => " (not installed)",
        };
        let (is, is_32) = (missing(HOOK_LIB), missing(HOOK_LIB_32));
        ctx.log(format!("hook {HOOK_LIB}{is}, armhf copy {HOOK_LIB_32}{is_32}"));
        true
    }

    /// Once per launch: one store read and one stat.
    fn game_environment(&mut self, ctx: &Context, game: &GameInfo, env: &mut Env) {
        let safe_mode = ctx.is_on(KEY_SAFE_MODE);
        let plan = plan(game, safe_mode, |path| ctx.sysfs().exists(path));
        contribute(game, &plan, env);
        let or = |text: &[u8], other: &str| match text {
            b"" => other.to_owned(),
            text => show(text).into_owned(),
        };
        let what = match plan.preload {
            Some(lib) => format!("LD_PRELOAD {lib}"),
            None => format!("no hook preload: {}", plan.why),
        };
        let (game, abi) = (or(&game.definition, "a game"), or(&game.abi, "aarch64"));
        ctx.log(format!("{game} ({abi}): {what}"));
    }
}
