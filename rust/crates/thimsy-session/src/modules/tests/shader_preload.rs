// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! ShaderPreload (SHADER-PKG): the plane hook in a game's environment per ABI, none for a definition's "hook: none" or
//! a linked hook, none in safe mode (sys.thimsy.safe_mode=1, S-26b), only when the copy is installed, one copy whatever
//! an earlier module added, and the launch's rotation for whatever turns the picture, the hook in the game or not. The
//! pure parts directly; the module in its host, with the installed files under the test's root.

use crate::core::module::{Context, Env, GameInfo, Module, Services};
use crate::modules::launch::spec::{check_against_definition, parse_spec};
use crate::modules::shader_preload::*;
use crate::testing::{FakeServices, Rig, text};

const SDL: &str = "/usr/lib/libSDL2-2.0.so.0";
const SDL_32: &str = "/usr/lib32/libSDL2-2.0.so.0";

/// A launch as the Launch module hands it on; `hook` is launch.json's field, empty when there is none.
fn game(definition: &str, kind: &str, abi: &str, hook: &str) -> GameInfo {
    let mut game = GameInfo {
        definition: definition.into(),
        kind: kind.into(),
        abi: abi.into(),
        hook: if hook == "none" { "off" } else { "on" }.into(),
        display: "kms".into(),
        ..GameInfo::default()
    };
    if !hook.is_empty() {
        extra(&mut game, "hook", hook);
    }
    game
}

fn extra(game: &mut GameInfo, name: &str, value: &str) {
    game.extra.insert(name.into(), value.into());
}

fn ppsspp() -> GameInfo {
    game("ppsspp", "standalone", "aarch64", "preload")
}

fn port_32() -> GameInfo {
    game("port32", "port", "armhf", "preload")
}

fn static_port() -> GameInfo {
    game("static-port", "port", "aarch64", "none")
}

fn retroarch() -> GameInfo {
    game("retroarch", "retroarch", "aarch64", "linked")
}

/// Both copies installed
fn both(path: &str) -> bool {
    path == HOOK_LIB || path == HOOK_LIB_32
}

/// Only the aarch64 copy (today's images: no armhf userland yet)
fn only_64(path: &str) -> bool {
    path == HOOK_LIB
}

fn nothing(_path: &str) -> bool {
    false
}

// ---- The pure parts ----

#[test]
fn hook_mode_from_the_launch() {
    assert_eq!(hook_mode(&ppsspp()), HookMode::Preload);
    assert_eq!(hook_mode(&retroarch()), HookMode::Linked);
    assert_eq!(hook_mode(&static_port()), HookMode::None);
    // No raw field: Launch's own defaults from the kind.
    let mode = |definition, kind| hook_mode(&game(definition, kind, "", ""));
    assert_eq!(mode("retroarch", "retroarch"), HookMode::Linked);
    assert_eq!(mode("ppsspp", "standalone"), HookMode::Preload);
    // "off" wins over a field that says otherwise.
    let mut off = game("x", "port", "aarch64", "preload");
    off.hook = "off".into();
    assert_eq!(hook_mode(&off), HookMode::None);
    // An unknown raw value falls back to the kind's default.
    let unknown = game("x", "port", "aarch64", "maybe");
    assert_eq!(hook_mode(&unknown), HookMode::Preload);
    assert_eq!(HookMode::Linked.name(), "linked");
    assert_eq!(HookMode::Preload.name(), "preload");
    assert_eq!(HookMode::None.name(), "none");
}

#[test]
fn one_copy_per_abi() {
    assert_eq!(
        hook_lib_for(b"aarch64"),
        "/usr/lib/thimsy/libthimsy-plane.so"
    );
    assert_eq!(hook_lib_for(b""), "/usr/lib/thimsy/libthimsy-plane.so");
    assert_eq!(
        hook_lib_for(b"armhf"),
        "/usr/lib32/thimsy/libthimsy-plane.so"
    );
    for hook in [
        HOOK_LIB,
        HOOK_LIB_32,
        "libthimsy-plane.so",
        "/opt/x/libthimsy-plane.so",
    ] {
        assert!(is_hook_lib(hook.as_bytes()), "{hook}");
    }
    for other in [
        "/usr/lib/thimsy/libthimsy-plane.so.1",
        "/usr/lib/notlibthimsy-plane.so",
        SDL,
        "",
    ] {
        assert!(!is_hook_lib(other.as_bytes()), "{other}");
    }
}

#[test]
fn with_hook_keeps_one_copy_and_the_order() {
    let with = |preload: &str, keep| text(with_hook(preload.as_bytes(), keep));
    let hook = Some(HOOK_LIB);
    assert_eq!(with("", hook), HOOK_LIB);
    assert_eq!(with("", None), "");
    assert_eq!(with(SDL, hook), format!("{SDL}:{HOOK_LIB}"));
    // Already there: left where it was.
    let there = format!("{SDL}:{HOOK_LIB}:/x.so");
    assert_eq!(with(&there, hook), there);
    // The other ABI's copy and a second copy go.
    let more = format!("{HOOK_LIB}:{SDL}:{HOOK_LIB_32}:{HOOK_LIB}");
    assert_eq!(with(&more, hook), format!("{HOOK_LIB}:{SDL}"));
    let wrong = format!("{HOOK_LIB}:{SDL}");
    assert_eq!(
        with(&wrong, Some(HOOK_LIB_32)),
        format!("{SDL}:{HOOK_LIB_32}")
    );
    // None kept: every copy goes, the rest stays.
    let mixed = format!("{SDL} {HOOK_LIB}::/x.so");
    assert_eq!(with(&mixed, None), format!("{SDL}:/x.so"));
    assert_eq!(with(HOOK_LIB, None), "");
    // ld.so's separators: spaces and colons, empty entries dropped.
    assert_eq!(with(" /a.so  /b.so: :", None), "/a.so:/b.so");
}

#[test]
fn plan_per_abi_and_definition() {
    let p = plan(&ppsspp(), false, both);
    assert_eq!(p.preload, Some(HOOK_LIB));
    assert!(p.runs);
    assert!(p.rotation);
    assert_eq!(plan(&port_32(), false, both).preload, Some(HOOK_LIB_32));
    // An armhf port on an image without the armhf copy: no hook, said why.
    let p = plan(&port_32(), false, only_64);
    assert_eq!(p.preload, None);
    assert_eq!(p.why, format!("not installed: {HOOK_LIB_32}"));
    assert!(!p.runs);
    assert!(p.rotation); // its SDL turns the picture without the hook
    // Nothing installed at all.
    assert_eq!(plan(&ppsspp(), false, nothing).preload, None);
    // The definition's "hook: none".
    let p = plan(&static_port(), false, both);
    assert_eq!(p.preload, None);
    assert_eq!(p.why, "hook off");
    assert!(!p.runs);
    assert!(!p.rotation);
    // Linked: no preload, but the hook is in the program and gets the rotation, whatever is installed.
    let p = plan(&retroarch(), false, nothing);
    assert_eq!(p.preload, None);
    assert!(p.runs);
    assert!(p.rotation);
    // A Wayland launch gets nothing.
    let mut wayland = game("dolphin", "standalone", "aarch64", "preload");
    wayland.display = "wayland".into();
    let p = plan(&wayland, false, both);
    assert_eq!(p.preload, None);
    assert!(!p.runs);
    assert!(!p.rotation);
}

#[test]
fn safe_mode_preloads_nothing() {
    let p = plan(&ppsspp(), true, both);
    assert_eq!(p.preload, None);
    assert_eq!(p.why, "safe mode");
    assert!(!p.runs);
    assert!(p.rotation); // the panel is still mounted turned
    assert_eq!(plan(&port_32(), true, both).preload, None);
    // The linked hook is part of the program and stays, told to stay unused (THIMSY_HOOK=none).
    let p = plan(&retroarch(), true, both);
    assert_eq!(p.preload, None);
    assert!(!p.runs);
    assert!(p.rotation);
    assert!(p.hook_off);
}

/// What the plan for a launch puts into an environment.
fn environment(game: &GameInfo, safe_mode: bool, mut env: Env) -> Env {
    contribute(game, &plan(game, safe_mode, both), &mut env);
    env
}

/// THIMSY_HOOK=none for "hook: none" and safe mode, so a program that links the hook (Thimsy's SDL) leaves it unused
/// (CU-SDL-PATCH-13); never otherwise.
#[test]
fn hook_off_for_linked_copies() {
    let off = |game: &GameInfo, safe_mode| plan(game, safe_mode, both).hook_off;
    assert!(!off(&ppsspp(), false));
    assert!(!off(&retroarch(), false));
    assert!(off(&static_port(), false));
    assert!(off(&ppsspp(), true));
    let mut wayland = game("dolphin", "standalone", "aarch64", "preload");
    wayland.display = "wayland".into();
    assert!(!off(&wayland, true));

    assert!(!environment(&ppsspp(), false, Env::default()).has(HOOK_VAR));
    let safe = environment(&ppsspp(), true, Env::default());
    assert_eq!(safe.get(HOOK_VAR), b"none");
    assert!(!safe.has("LD_PRELOAD"));
    let none = environment(&static_port(), false, Env::default());
    assert_eq!(none.get("THIMSY_HOOK"), b"none");
}

#[test]
fn rotation_only_from_the_launch() {
    let mut g = ppsspp();
    assert_eq!(rotation_of(&g), None);
    for rotation in ["0", "90", "180", "270"] {
        extra(&mut g, "rotation", rotation);
        assert_eq!(rotation_of(&g), Some(rotation.as_bytes()));
    }
    extra(&mut g, "rotation", "45");
    assert_eq!(rotation_of(&g), None);

    extra(&mut g, "rotation", "90");
    let env = environment(&g, false, Env::default());
    assert_eq!(env.get("THIMSY_PANEL_ROTATION"), b"90");
    assert_eq!(text(env.get("LD_PRELOAD")), HOOK_LIB);
    // "hook: none" and no turn asked of SDL: no rotation, and no LD_PRELOAD left behind.
    let mut off = Env::default();
    off.set("LD_PRELOAD", HOOK_LIB);
    let mut none = static_port();
    extra(&mut none, "rotation", "90");
    let off = environment(&none, false, off);
    assert!(!off.has("THIMSY_PANEL_ROTATION"));
    assert!(!off.has("LD_PRELOAD"));
    // The same definition with rotation mode "sdl": Thimsy's SDL turns it, so it is told by how much.
    extra(&mut none, "rotation_mode", "sdl");
    let off = environment(&none, false, off);
    assert_eq!(off.get("THIMSY_PANEL_ROTATION"), b"90");
    assert_eq!(off.get("THIMSY_HOOK"), b"none");
    assert!(!off.has("LD_PRELOAD"));
}

// ---- The module ----

/// The session's own part of a game's environment, before every module's.
struct Gpu;

impl Module for Gpu {
    fn name(&self) -> &'static str {
        "Gpu"
    }

    fn game_environment(&mut self, _ctx: &Context, _game: &GameInfo, env: &mut Env) {
        env.set("GALLIUM_DRIVER", "softpipe");
    }
}

/// Stands in for the Launch module, which sorts before ShaderPreload and adds the hook for "hook: preload" (and
/// Thimsy's SDL2 ahead of it for "sdl: preload") without a look at safe mode. Here it adds the wrong ABI's copy too, to
/// show that ShaderPreload leaves exactly one.
struct Launch;

impl Module for Launch {
    fn name(&self) -> &'static str {
        "Launch"
    }

    fn game_environment(&mut self, _ctx: &Context, game: &GameInfo, env: &mut Env) {
        env.set("SDL_VIDEODRIVER", "kmsdrm");
        let preloads = |field: &str| {
            let field = game.extra.get(field.as_bytes());
            field.is_some_and(|value| value == b"preload")
        };
        let (right, wrong, sdl) = match &game.abi[..] {
            b"armhf" => (HOOK_LIB_32, HOOK_LIB, SDL_32),
            _ => (HOOK_LIB, HOOK_LIB_32, SDL),
        };
        if preloads("hook") {
            env.prepend("LD_PRELOAD", right);
            env.append("LD_PRELOAD", wrong);
        }
        if preloads("sdl") {
            env.prepend("LD_PRELOAD", sdl);
        }
    }
}

fn started(installed: &[&str], with_launch: bool) -> Rig {
    let mut modules = vec![make(), Box::new(Gpu)];
    if with_launch {
        modules.push(Box::new(Launch));
    }
    let r = Rig::new(modules, FakeServices::new("{}", "rk3566"));
    for lib in installed {
        r.write(lib, "");
    }
    r.start();
    r
}

fn preload(env: &Env) -> String {
    text(env.get("LD_PRELOAD"))
}

#[test]
fn preloads_the_installed_copy_per_abi() {
    let r = started(&[HOOK_LIB], false);
    assert_eq!(r.host.names(), ["Gpu", "ShaderPreload"]);
    assert!(r.logged("(not installed)")); // the armhf copy

    let env = r.game_environment(&ppsspp());
    assert_eq!(preload(&env), HOOK_LIB);
    assert_eq!(env.get("GALLIUM_DRIVER"), b"softpipe");
    assert!(r.logged("ppsspp (aarch64): LD_PRELOAD /usr/lib/thimsy/libthimsy-plane.so"));

    // The armhf copy is not installed: an armhf port runs without the hook.
    assert!(!r.game_environment(&port_32()).has("LD_PRELOAD"));
    assert!(r.logged("port32 (armhf): no hook preload: not installed"));

    r.write(HOOK_LIB_32, ""); // checked at each launch, not cached
    assert_eq!(preload(&r.game_environment(&port_32())), HOOK_LIB_32);

    // The definition's "hook: none" and a linked hook.
    assert!(!r.game_environment(&static_port()).has("LD_PRELOAD"));
    assert!(!r.game_environment(&retroarch()).has("LD_PRELOAD"));
}

#[test]
fn safe_mode_keeps_the_hook_out() {
    let r = started(&[HOOK_LIB, HOOK_LIB_32], true);
    assert_eq!(r.host.names(), ["Gpu", "Launch", "ShaderPreload"]);
    r.set(KEY_SAFE_MODE, "1");

    // Launch added both copies; in safe mode none is left, and Launch's other variables stay.
    let env = r.game_environment(&ppsspp());
    assert!(!env.has("LD_PRELOAD"));
    assert_eq!(env.get("SDL_VIDEODRIVER"), b"kmsdrm");
    assert!(r.logged("ppsspp (aarch64): no hook preload: safe mode"));
    assert_eq!(env.get("THIMSY_HOOK"), b"none"); // Thimsy's SDL leaves its linked copy unused

    // Thimsy's SDL2 stays; only the hook goes.
    let mut port = port_32();
    extra(&mut port, "sdl", "preload");
    assert_eq!(preload(&r.game_environment(&port)), SDL_32);

    // Safe mode over (the next boot): the hook again, read at the launch.
    r.set(KEY_SAFE_MODE, "");
    let env = r.game_environment(&ppsspp());
    assert_eq!(preload(&env), HOOK_LIB);
    assert!(!env.has("THIMSY_HOOK"));
    r.set(KEY_SAFE_MODE, "0");
    assert_eq!(preload(&r.game_environment(&ppsspp())), HOOK_LIB);
}

/// Both RG ARCs' panels are mounted turned. Safe mode takes the hook out of a game, not the turn: PPSSPP, Flycast and
/// the browser lay on their side there. From Nano's launch.json through Launch's own parser, with the key written out
/// as SafeMode writes it.
#[test]
fn a_game_is_upright_on_a_turned_panel_in_safe_mode_too() {
    let r = started(&[HOOK_LIB], true);
    let launched = |json: &str, kind: &str, safe| {
        let mut spec = parse_spec(json.as_bytes()).unwrap();
        let checked = check_against_definition(&mut spec, kind.as_bytes(), false, safe);
        assert_eq!(checked, Ok(()));
        spec.game_info()
    };
    let ppsspp = r#"{"definition": "ppsspp", "argv": ["/usr/bin/ppsspp"], "rotation": 90, "hook": "preload",
        "rotation_mode": "sdl"}"#;
    let retroarch = r#"{"definition": "retroarch", "argv": ["/usr/bin/retroarch"], "rotation": 90,
        "rotation_mode": "none"}"#;
    for safe in [false, true] {
        r.set("sys.thimsy.safe_mode", if safe { "1" } else { "" });
        let (hook, lib) = if safe { ("none", "") } else { ("", HOOK_LIB) };
        let env = r.game_environment(&launched(ppsspp, "standalone", safe));
        assert_eq!(env.get("THIMSY_PANEL_ROTATION"), b"90");
        assert_eq!(preload(&env), lib);
        assert_eq!(text(env.get("THIMSY_HOOK")), hook);
        let env = r.game_environment(&launched(retroarch, "retroarch", safe)); // the hook is linked in
        assert_eq!(env.get("THIMSY_PANEL_ROTATION"), b"90");
        assert!(!env.has("LD_PRELOAD"));
        assert_eq!(text(env.get("THIMSY_HOOK")), hook);
    }
}

#[test]
fn one_copy_after_launch_and_sdl_stays_ahead() {
    let r = started(&[HOOK_LIB, HOOK_LIB_32], true);

    // Launch prepended the right copy and (here) appended the wrong one: one right copy is left.
    assert_eq!(preload(&r.game_environment(&ppsspp())), HOOK_LIB);

    // With Thimsy's SDL2 preloaded it stays ahead of the hook.
    let mut port = port_32();
    extra(&mut port, "sdl", "preload");
    extra(&mut port, "rotation", "270");
    let env = r.game_environment(&port);
    assert_eq!(preload(&env), format!("{SDL_32}:{HOOK_LIB_32}"));
    assert_eq!(env.get("THIMSY_PANEL_ROTATION"), b"270");

    // "hook: none" takes out nothing but the hook, and Launch added none.
    let mut none = static_port();
    extra(&mut none, "sdl", "preload");
    let env = r.game_environment(&none);
    assert_eq!(preload(&env), SDL);
    assert!(!env.has("THIMSY_PANEL_ROTATION"));
}

#[test]
fn an_image_without_the_hook_changes_nothing() {
    let r = started(&[], false);
    assert!(r.logged("hook /usr/lib/thimsy/libthimsy-plane.so (not installed)"));
    let env = r.game_environment(&ppsspp());
    assert_eq!(env.entries(), [b"GALLIUM_DRIVER=softpipe"]);
}
