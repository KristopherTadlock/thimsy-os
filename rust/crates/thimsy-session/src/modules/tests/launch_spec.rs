// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Launch module's pure parts: launch.json and the definition check (OA-45's port rule, safe mode), the game's
//! environment and groups, the stage's command line, the launch channel's messages, and Keep Running's rule and lists.

use thimsy_base::json::{self, Value};
use thimsy_base::process::{SIGCONT, SIGKILL, SIGTERM, Status};

use super::launch::{PPSSPP_LAUNCH, PPSSPP_TV, RETROARCH_LAUNCH, texts};
use crate::core::accounts::{NANO_GROUPS, launch_groups, parse_ids};
use crate::core::module::{Env, GameInfo};
use crate::modules::launch::channel::{FromStage, exited_message, parse_message};
use crate::modules::launch::parked::{
    ParkedEntry, guards_port_devices, keep_running_here, parked_close_arg, parked_json, parked_key,
};
use crate::modules::launch::screen::built_in_connector;
use crate::modules::launch::spec::*;
use crate::modules::launch::start::{
    SDL_LIB_32, TURN_COPY_VAR, merge_game_environment, overlay_environment, stage_argv,
};
use crate::modules::launch::{close_limit, stage_close_wait};
use crate::modules::shader_preload::HOOK_LIB_32;
use crate::testing::text;

fn parsed(text: impl AsRef<[u8]>) -> Spec {
    parse_spec(text.as_ref()).expect("a launch.json")
}

fn parse(text: &[u8]) -> Value {
    json::parse(text, Default::default()).expect("JSON")
}

fn spec(definition: &str, kind: &str) -> Spec {
    Spec {
        definition: definition.into(),
        kind: kind.into(),
        ..Spec::default()
    }
}

fn extra<'a>(game: &'a GameInfo, name: &str) -> Option<&'a [u8]> {
    game.extra.get(name.as_bytes()).map(Vec::as_slice)
}

// ---- launch.json and the definition ---------------------------------------------------------------------------------

#[test]
fn parses_the_contract() {
    let s = parsed(RETROARCH_LAUNCH);
    assert_eq!(s.definition, "retroarch");
    assert_eq!(s.kind, b"retroarch");
    assert_eq!(s.argv.len(), 4);
    assert_eq!(s.argv[0], b"/usr/bin/retroarch");
    assert_eq!(s.env.len(), 2);
    assert_eq!(s.env[0].0, "LANG");
    assert_eq!(s.display, "kms");
    assert_eq!(s.sdl, "system");
    assert_eq!(s.hook, "");
    assert_eq!(s.rotation, 270);
    assert_eq!(s.output, b"DSI-1");
    assert_eq!(s.extra[&b"rom"[..]], b"/storage/G/snes/a.sfc");
}

/// An old rip on an ext4 drive or a network share can have a Latin-1 name. Nano lists it and writes the name as it is;
/// the game starts, comes back on another screen and stands in the parked list under those bytes.
#[test]
fn a_file_name_that_is_no_utf8_starts() {
    let rom = b"/storage/G/gb/Pok\xe9mon.gb";
    let json = [
        &b"{\"definition\": \"x\", \"argv\": [\"/a\", \""[..],
        rom,
        b"\"], \"rom\": \"",
        rom,
        b"\"}",
    ];
    let mut s = parsed(json.concat());
    assert_eq!(s.argv.len(), 2);
    assert_eq!(s.argv[1], rom);
    assert_eq!(s.rom, rom);
    s.move_to(b"HDMI-A-1");
    let back = parsed(&s.text);
    assert_eq!(back.output, b"HDMI-A-1");
    assert_eq!(back.argv, s.argv);
    let parked = parked_json(&[ParkedEntry {
        n: 1,
        rom: rom.to_vec(),
        ..ParkedEntry::default()
    }]);
    let quoted = [b"\"", &rom[..], b"\""].concat();
    assert!(parked.windows(quoted.len()).any(|part| part == quoted));
}

/// The stage's ladder is the launch's close_grace_ms, 3 s more and the kill (thimsy-stage's ladder.rs).
#[test]
fn the_close_waits_follow_the_launchs_grace() {
    let s = parsed(r#"{"definition": "x", "argv": ["/a"]}"#);
    assert_eq!(s.close_grace, STAGE_GRACE_MS);
    assert_eq!(stage_close_wait(s.close_grace), 7000);
    assert_eq!(close_limit(s.close_grace), 10000);
    let s = parsed(r#"{"definition": "x", "argv": ["/a"], "close_grace_ms": 15000}"#);
    assert_eq!(s.close_grace, 15000);
    assert_eq!(stage_close_wait(s.close_grace), 19000);
    assert_eq!(close_limit(s.close_grace), 22000);
}

#[test]
fn refuses_what_it_cannot_run() {
    for bad in [
        "not json",
        "[]",
        r#"{"version": 2, "definition": "x", "argv": ["/a"]}"#,
        r#"{"argv": ["/a"]}"#,
        r#"{"definition": "../etc", "argv": ["/a"]}"#,
        r#"{"definition": "x", "argv": []}"#,
        r#"{"definition": "x", "argv": [""]}"#,
        r#"{"definition": "x", "argv": "/a"}"#,
        r#"{"definition": "x", "argv": ["/a"], "env": {"1BAD": "v"}}"#,
        r#"{"definition": "x", "argv": ["/a"], "env": {"A": 1}}"#,
        r#"{"definition": "x", "argv": ["/a"], "rotation": 45}"#,
        r#"{"definition": "x", "argv": ["/a"], "close_grace_ms": -1}"#,
        r#"{"definition": "x", "argv": ["/a"], "close_grace_ms": 60001}"#,
        r#"{"definition": "x", "argv": ["/a"], "close_grace_ms": "15000"}"#,
        r#"{"definition": "x", "argv": ["/a"], "display": "x11"}"#,
        r#"{"definition": "x", "argv": ["/a"], "hook": "maybe"}"#,
        r#"{"definition": "x", "argv": ["/a"], "sdl": "bundled"}"#,
        r#"{"definition": "x", "argv": ["/a"], "abi": "x86"}"#,
        r#"{"definition": "x", "argv": ["/a"], "cwd": "relative"}"#,
    ] {
        let refused = parse_spec(bad.as_bytes()).err();
        assert!(refused.is_some_and(|why| !why.is_empty()), "{bad}");
    }
}

#[test]
fn definition_ids() {
    assert!(valid_definition_id(b"retroarch"));
    assert!(valid_definition_id(b"user-duckstation.v2"));
    assert!(!valid_definition_id(b""));
    assert!(!valid_definition_id(b".hidden"));
    assert!(!valid_definition_id(b"a/b"));
    assert!(!valid_definition_id(b"Upper"));
    assert!(!valid_definition_id(&[b'a'; 65]));
}

#[test]
fn the_definition_decides_the_kind_and_only_a_port_gets_to_be_one() {
    let kind = |definition: &str| text(definition_kind(&parse(definition.as_bytes())));
    assert_eq!(kind(r#"{"launch": {"linux": [{"kind": "port"}]}}"#), "port");
    let both = r#"{"kind": "standalone", "launch": {"linux": {"kind": "port"}}}"#;
    assert_eq!(kind(both), "standalone");
    assert_eq!(kind(r#"{"id": "x"}"#), "");

    let check = |s: &mut Spec, kind: &str, browser, safe_mode| {
        check_against_definition(s, kind.as_bytes(), browser, safe_mode)
    };
    // The kind comes from the definition; hook defaults by kind.
    let mut s = spec("x", "");
    assert_eq!(check(&mut s, "standalone", false, false), Ok(()));
    assert_eq!(s.kind, b"standalone");
    assert_eq!(s.hook, "preload");
    let mut ra = spec("retroarch", "retroarch");
    assert_eq!(check(&mut ra, "", false, false), Ok(()));
    assert_eq!(ra.hook, "linked");
    // A launch.json that calls itself a port is not one unless its definition says so (OA-45).
    let port = || spec("fake", "port");
    assert!(check(&mut port(), "", false, false).is_err());
    assert!(check(&mut port(), "standalone", false, false).is_err());
    assert_eq!(check(&mut port(), "port", false, false), Ok(()));
    let safe = check(&mut port(), "port", false, true);
    assert_eq!(safe, Err("safe mode starts no ports".into()));
    assert!(check(&mut spec("x", ""), "", false, false).is_err()); // no kind anywhere
    assert!(check(&mut spec("x", "applet"), "", false, false).is_err());
    // CU-BROWSER: only the definition, and only an app, makes a launch a browser.
    let mut b = spec("cog", "");
    assert_eq!(check(&mut b, "app", true, false), Ok(()));
    assert!(b.browser);
    let mut nb = spec("cog", "");
    nb.extra.insert(b"browser".into(), b"1".into()); // launch.json's word alone never does
    assert_eq!(check(&mut nb, "app", false, false), Ok(()));
    assert!(!nb.browser);
    let mut sb = spec("x", "");
    assert_eq!(check(&mut sb, "standalone", true, false), Ok(()));
    assert!(!sb.browser);
    // The game's info follows the definition too: launch.json's "browser" field is not copied.
    assert_eq!(extra(&nb.game_info(), "browser"), None);
    assert_eq!(extra(&b.game_info(), "browser"), Some(&b"1"[..]));
    let all = [USER_DEFINITIONS, SHIPPED_DEFINITIONS];
    assert_eq!(definition_dirs(false, ""), all);
    assert_eq!(definition_dirs(true, ""), [SHIPPED_DEFINITIONS]);
    assert_eq!(definition_dirs(false, "user"), all);
    assert_eq!(definition_dirs(false, "image"), [SHIPPED_DEFINITIONS]);
}

#[test]
fn groups_uinput_only_for_a_port() {
    let base = ["video", "render", "input", "audio", "library"];
    assert_eq!(NANO_GROUPS, base); // the stage's too: never uinput
    for kind in ["retroarch", "standalone", "app"] {
        assert_eq!(launch_groups(kind.as_bytes()), base, "{kind}");
    }
    let port = [&base[..], &["uinput"]].concat();
    assert_eq!(launch_groups(b"port"), port);
    let ids =
        parse_ids(b"root:x:0:\n# comment\nvideo:x:44:nano\nbroken\nuinput:x:990:\nbad:x:zz:\n");
    assert_eq!(ids.len(), 3);
    assert_eq!(ids[&b"video"[..]], 44);
    assert_eq!(ids[&b"uinput"[..]], 990);
    assert!(!ids.contains_key(&b"bad"[..]));
}

/// overlay_environment for a game, with these libraries installed
fn overlay(game: &GameInfo, with_stage: bool, installed: &[&str]) -> Env {
    let mut env = Env::default();
    overlay_environment(game, with_stage, |lib| installed.contains(&lib), &mut env);
    env
}

#[test]
fn the_games_environment() {
    let s = parsed(
        r#"{"definition": "p", "kind": "port", "argv": ["/a"], "hook": "preload", "sdl": "preload", "abi": "armhf",
            "env": {"LD_PRELOAD": "/own.so", "ALSA_CARD": "9", "X": "1"}}"#,
    );
    let g = s.game_info();
    assert_eq!(g.hook, b"on");
    assert_eq!(extra(&g, "hook"), Some(&b"preload"[..]));
    assert_eq!(extra(&g, "definition"), None);
    assert_eq!(extra(&g, "rotation"), Some(&b"0"[..])); // no rotation in launch.json reads 0
    let r = parsed(r#"{"definition": "r", "kind": "retroarch", "argv": ["/a"], "rotation": 270}"#);
    assert_eq!(extra(&r.game_info(), "rotation"), Some(&b"270"[..]));
    let e = overlay(&g, true, &[HOOK_LIB_32, SDL_LIB_32]);
    let value = |env: &Env, name: &str| text(env.get(name));
    assert_eq!(value(&e, "SDL_VIDEODRIVER"), "kmsdrm");
    assert_eq!(value(&e, "SDL_JOYSTICK_HIDAPI"), "0");
    assert_eq!(value(&e, "SDL_JOYSTICK_DISABLE_UDEV"), "1"); // a pad that joins mid-game is seen
    assert_eq!(value(&e, "THIMSY_OVERLAY_SOCK"), "/run/thimsy/overlay.sock");
    assert_eq!(value(&e, "THIMSY_RESCUE_SOCK"), "/run/thimsy/rescue.sock"); // the CPU Quick Menu (D13c)
    let both = format!("{SDL_LIB_32}:{HOOK_LIB_32}");
    assert_eq!(value(&e, "LD_PRELOAD"), both);
    // No stage, a missing library, hook none, wayland.
    let f = overlay(&g, false, &[]);
    assert!(!f.has("THIMSY_OVERLAY_SOCK"));
    assert!(!f.has("THIMSY_RESCUE_SOCK"));
    assert!(!f.has("LD_PRELOAD"));
    let wayland = |game: &GameInfo| GameInfo {
        display: b"wayland".into(),
        ..game.clone()
    };
    assert_eq!(overlay(&wayland(&g), true, &[]).len(), 0);

    // ORIENT D4d (CU-W40-D4-4): rotation_mode hook asks the hook for its turned copy, only with the hook in. CU-TURN-6:
    // a port on a turned panel: whatever its script starts is turned, except what turns itself. An emulator on Thimsy's
    // SDL, a port that turns nothing, one without the hook, and an unturned output get none.
    assert!(!e.has(TURN_COPY_VAR));
    let turned = |kind: &str, mode: &str, hook: &str, rotation: &str| {
        let mut game = g.clone();
        game.kind = kind.into();
        for (name, value) in [
            ("rotation_mode", mode),
            ("hook", hook),
            ("rotation", rotation),
        ] {
            game.extra.insert(name.into(), value.into());
        }
        game
    };
    let turn_copy = |kind: &str, mode: &str, hook: &str, rotation: &str| {
        let env = overlay(&turned(kind, mode, hook, rotation), true, &[]);
        let set = env.has(TURN_COPY_VAR).then(|| value(&env, TURN_COPY_VAR));
        set.unwrap_or("unset".into())
    };
    assert_eq!(turn_copy("port", "hook", "preload", "90"), "1");
    assert_eq!(turn_copy("port", "hook", "linked", "90"), "1");
    assert_eq!(turn_copy("port", "hook", "none", "90"), "unset");
    let w = overlay(
        &wayland(&turned("port", "hook", "preload", "90")),
        true,
        &[],
    );
    assert!(!w.has(TURN_COPY_VAR));
    assert_eq!(turn_copy("port", "sdl", "preload", "90"), "auto");
    assert_eq!(turn_copy("port", "sdl", "preload", "180"), "auto");
    assert_eq!(turn_copy("port", "hook", "preload", "270"), "1");
    assert_eq!(turn_copy("port", "sdl", "preload", "0"), "unset");
    assert_eq!(turn_copy("port", "hook", "preload", "0"), "unset");
    assert_eq!(turn_copy("port", "sdl", "none", "90"), "unset");
    assert_eq!(turn_copy("port", "none", "preload", "90"), "unset");
    assert_eq!(turn_copy("standalone", "sdl", "preload", "90"), "unset");
    // From launch.json as Nano writes it: rotation_mode reaches the environment through GameInfo::extra.
    let hs = parsed(
        r#"{"definition": "p", "kind": "port", "argv": ["/a"], "rotation": 90, "rotation_mode": "hook"}"#,
    );
    let he = overlay(&hs.game_info(), true, &[]);
    assert_eq!(value(&he, "THIMSY_TURN_COPY"), "1");

    // The session's values win, LD_PRELOAD joins with the session's first.
    let mut session = Env::default();
    session.set("ALSA_CARD", "1");
    session.set("LD_PRELOAD", "/usr/lib/thimsy/libthimsy-plane.so");
    let env = merge_game_environment(&s, &session);
    assert_eq!(value(&env, "ALSA_CARD"), "1");
    assert_eq!(value(&env, "X"), "1");
    assert_eq!(
        value(&env, "LD_PRELOAD"),
        "/usr/lib/thimsy/libthimsy-plane.so:/own.so"
    );
    // Never init's HOME=/, which is read-only: /storage unless the definition names its own. The caches stay the game's
    // (~/.cache), not Nano's.
    assert_eq!(value(&env, "HOME"), "/storage");
    assert!(!env.has("XDG_CACHE_HOME"));
    let mut own = s;
    own.env.push(("HOME".into(), b"/storage/ports/x".into()));
    let env = merge_game_environment(&own, &session);
    assert_eq!(value(&env, "HOME"), "/storage/ports/x");
    // The session's limit on Mesa's cache is a default: the definition's own wins.
    const LIMIT: &str = "MESA_SHADER_CACHE_MAX_SIZE";
    session.set(LIMIT, "16M");
    let env = merge_game_environment(&own, &session);
    assert_eq!(value(&env, LIMIT), "16M");
    own.env.push((LIMIT.into(), b"200M".into()));
    let env = merge_game_environment(&own, &session);
    assert_eq!(value(&env, LIMIT), "200M");
}

#[test]
fn the_stages_argv() {
    let mut s = spec("ppsspp", "");
    s.output = b"HDMI-A-1".into();
    s.rotation = 90;
    let game = b"/sys/fs/cgroup/thimsy/launch-2/game";
    let argv = stage_argv(
        b"/usr/bin/thimsy-stage",
        &s,
        game,
        LAUNCH_JSON.as_bytes(),
        b"",
    );
    let want = "/usr/bin/thimsy-stage --display kms --def ppsspp --output HDMI-A-1 --rotation 90 --cgroup \
                /sys/fs/cgroup/thimsy/launch-2/game --launch /run/thimsy/launch.json";
    assert_eq!(texts(&argv), want.split(' ').collect::<Vec<_>>());
    s.output.clear();
    assert_eq!(stage_argv(b"st", &s, b"", b"", b"").len(), 7);
    let argv = stage_argv(b"st", &s, b"", b"", b"/r/sys");
    assert_eq!(argv.last().unwrap(), b"/r/sys");
}

// ---- The launch channel ---------------------------------------------------------------------------------------------

#[test]
fn messages() {
    let parse = |packet: &str| parse_message(packet.as_bytes());
    let bad = |packet: &str| assert!(parse(packet).is_err(), "{packet}");
    let closed = |how: &str, saved| {
        Ok(FromStage::Closed {
            how: how.into(),
            saved,
        })
    };
    assert_eq!(parse("hello 1\n"), Ok(FromStage::Hello(1)));
    assert_eq!(
        parse("spawn stdin stderr"),
        Ok(FromStage::Spawn(vec![0, 2]))
    );
    assert_eq!(parse("spawn"), Ok(FromStage::Spawn(vec![])));
    bad("spawn stderr stdin"); // order
    bad("spawn stderr stderr");
    bad("spawn tty");
    assert_eq!(parse("frozen sleep"), Ok(FromStage::Frozen));
    assert_eq!(parse("thawed sleep"), Ok(FromStage::Thawed));
    assert_eq!(
        parse("freeze-failed sleep no cgroup here"),
        Ok(FromStage::FreezeFailed("no cgroup here".into()))
    );
    assert_eq!(
        parse("thaw-failed sleep x"),
        Ok(FromStage::ThawFailed("x".into()))
    );
    bad("frozen");
    assert_eq!(parse("closed graceful"), closed("graceful", false));
    assert_eq!(parse("closed graceful saved"), closed("graceful", true));
    assert_eq!(parse("closed killed saved"), closed("killed", true));
    bad("closed graceful save");
    bad("closed now saved");
    assert_eq!(parse("closed term"), closed("term", false));
    assert_eq!(parse("closed killed"), closed("killed", false));
    // ROOT-ORDERS-1: the stage's signals for the game, by name and only these three.
    assert_eq!(parse("signal term"), Ok(FromStage::Signal(SIGTERM)));
    assert_eq!(parse("signal cont"), Ok(FromStage::Signal(SIGCONT)));
    assert_eq!(parse("signal kill"), Ok(FromStage::Signal(SIGKILL)));
    bad("signal");
    bad("signal stop");
    bad("signal 9");
    bad("signal term 1"); // no pid is taken
    bad("closed now");
    bad("closed");
    bad("");
    bad("hello x");
    // Keep Running (parity item 19).
    assert_eq!(parse("parked"), Ok(FromStage::Parked));
    assert_eq!(parse("parked\n"), Ok(FromStage::Parked));
    assert_eq!(parse("unparked"), Ok(FromStage::Unparked));
    assert_eq!(
        parse("unpark-failed thaw not written"),
        Ok(FromStage::UnparkFailed("thaw not written".into()))
    );
    bad("parked x");
    bad("unparked 1");
    assert_eq!(exited_message(77, Status::Exited(3)), "exited 77 code 3");
    assert_eq!(
        exited_message(77, Status::Signaled(SIGKILL)),
        "exited 77 signal 9"
    );
}

#[test]
fn guarded_until_no_launched_program_is_left() {
    assert!(!guards_port_devices(false, false, true)); // no port has run: a game is no reason
    assert!(guards_port_devices(false, true, true));
    assert!(guards_port_devices(true, false, true)); // the port ended, a kept app lives
    assert!(!guards_port_devices(true, false, false));
}

// ---- Keep Running in Background (parity item 19) --------------------------------------------------------------------

fn entry(n: i32, definition: &str, package: &str, rom: &str) -> ParkedEntry {
    ParkedEntry {
        n,
        definition: definition.into(),
        package: package.into(),
        rom: rom.into(),
        ..ParkedEntry::default()
    }
}

#[test]
fn the_images_rule_and_the_parked_list() {
    // The marker, and MemTotal above Android's cutoff (nano_rules::low_mem): the ARC-D yes, the ARC-S and the cutoff
    // itself no; an unreadable MemTotal counts as low memory.
    assert!(keep_running_here(true, b"MemTotal:        1913408 kB\n"));
    assert!(keep_running_here(true, b"MemTotal:        1300001 kB\n"));
    assert!(!keep_running_here(true, b"MemTotal:        1300000 kB\n"));
    assert!(!keep_running_here(true, b"MemTotal:         964608 kB\n"));
    assert!(!keep_running_here(true, b""));
    assert!(!keep_running_here(false, b"MemTotal:        1913408 kB\n"));
    let mut e = [
        entry(3, "ppsspp", "org.ppsspp.ppsspp", "/r/\"odd\" name.iso"),
        entry(5, "portmaster-gui", "emu:portmaster-gui", ""),
    ];
    e[0].parked_at = 1234;
    let key = |entries: &[ParkedEntry]| text(parked_key(entries));
    assert_eq!(key(&e), "3:org.ppsspp.ppsspp,5:emu:portmaster-gui");
    assert_eq!(key(&[]), "");
    // Four kept emulators pass the store's 91 bytes: a value it refuses would leave the key without the newest, whose
    // players' devices padd would then take away. The oldest is left out instead.
    let mut four = [
        entry(1, "", "org.dolphinemu.dolphinemu", ""),
        entry(2, "", "org.azahar_emu.azahar", ""),
        entry(3, "", "me.magnum.melondualds", ""),
        entry(4, "", "com.flycast.emulator", ""),
    ];
    assert_eq!(
        key(&four),
        "2:org.azahar_emu.azahar,3:me.magnum.melondualds,4:com.flycast.emulator"
    );
    four[0].package = b"org.ppsspp.ppsspp".into(); // these fit: 90 bytes
    assert_eq!(
        key(&four),
        "1:org.ppsspp.ppsspp,2:org.azahar_emu.azahar,3:me.magnum.melondualds,4:com.flycast.emulator"
    );
    let v = parse(&parked_json(&e)); // escaped: a quote in a ROM's name stays one
    let at = |v: &Value, i: usize| v.elements()[i].clone();
    assert_eq!(v.elements().len(), 2);
    assert_eq!(at(&v, 0)["n"].as_int(), Some(3));
    assert_eq!(at(&v, 0)["rom"], "/r/\"odd\" name.iso".into());
    assert_eq!(at(&v, 0)["parked_at"].as_int(), Some(1234));
    assert_eq!(at(&v, 1)["package"], "emu:portmaster-gui".into());
    assert_eq!(at(&v, 1)["rom"], "".into());
    assert!(at(&v, 1)["closing"].is_null()); // written only for one that closes
    e[1].closing = true;
    let v = parse(&parked_json(&e));
    assert!(at(&v, 0)["closing"].is_null());
    assert!(at(&v, 1)["closing"].as_bool(false));
    assert_eq!(key(&e), "3:org.ppsspp.ppsspp"); // the key: those that stay
    assert!(matches!(parse(&parked_json(&[])), Value::Array(list) if list.is_empty()));
    assert_eq!(parked_close_arg(b"close:4"), Some(4));
    for bad in [
        "",
        "close",
        "close:",
        "close:-1",
        "close:0",
        "close:1x",
        "close:9999999999",
        "resume:4",
        "replace:4",
    ] {
        assert_eq!(parked_close_arg(bad.as_bytes()), None, "{bad}");
    }
}

/// A launch and the parked ones: the same package with the same content, or none asked, comes back; other content, or
/// any page for a browser, closes the parked one first; another package's stays parked.
#[test]
fn what_a_launch_means_for_the_parked_ones() {
    use ParkedUse::{Launch, Replace, Resume};
    use nano_rules::keep_rule::{Parked, ParkedUse};
    let mut e = vec![
        entry(3, "", "org.ppsspp.ppsspp", "/r/a.iso"),
        entry(5, "", "emu:cog", ""),
        entry(6, "", "org.ppsspp.ppsspp", "/r/b.iso"),
    ];
    let choice = |e: &[ParkedEntry], package: &str, rom: &str, url: &str| {
        let mut asked = spec("", "");
        asked.extra.insert(b"package".into(), package.into());
        (asked.rom, asked.url) = (rom.into(), url.into());
        asked.choice(e.iter().map(|e| Parked {
            n: e.n,
            package: &e.package,
            rom: &e.rom,
            closing: e.closing,
        }))
    };
    assert_eq!(choice(&e, "com.flycast.emulator", "/r/a.iso", ""), Launch);
    assert_eq!(choice(&e, "", "", ""), Launch);
    assert_eq!(choice(&e, "org.ppsspp.ppsspp", "/r/b.iso", ""), Resume(6));
    assert_eq!(choice(&e, "org.ppsspp.ppsspp", "", ""), Resume(6));
    assert_eq!(choice(&e, "org.ppsspp.ppsspp", "/r/c.iso", ""), Replace(6));
    // The newest counts.
    assert_eq!(choice(&e, "org.ppsspp.ppsspp", "/r/a.iso", ""), Replace(6));
    assert_eq!(choice(&e, "emu:cog", "", ""), Resume(5));
    assert_eq!(
        choice(&e, "emu:cog", "", "https://example.org/"),
        Replace(5)
    );
    e[2].closing = true; // on its way out: the older copy is the newest that stays
    assert_eq!(choice(&e, "org.ppsspp.ppsspp", "/r/b.iso", ""), Replace(3));
    assert_eq!(choice(&[], "org.ppsspp.ppsspp", "", ""), Launch);
}

/// The page counts only for a browser, and it is not in the game's info (its environment and logs).
#[test]
fn only_a_browsers_launch_has_a_page() {
    let json = r#"{"version": 1, "definition": "cog", "kind": "app", "argv": ["/c", "https://example.org/"],
        "browser": "1", "url": "https://example.org/"}"#;
    let mut s = parsed(json);
    assert_eq!(
        check_against_definition(&mut s, b"app", true, false),
        Ok(())
    );
    assert_eq!(s.url, b"https://example.org/");
    assert_eq!(extra(&s.game_info(), "url"), None);
    let mut s = parsed(json);
    // Not a browser's definition
    assert_eq!(
        check_against_definition(&mut s, b"app", false, false),
        Ok(())
    );
    assert_eq!(s.url, b"");
}

#[test]
fn a_moved_launchs_json_names_its_new_screen() {
    let mut s = parsed(PPSSPP_TV);
    s.move_to(b"");
    let back = parsed(&s.text);
    assert_eq!(s.output, b"");
    assert_eq!(back.output, b"");
    assert_eq!(back.rotation, 0); // as the program was started: a live turn counts from it
    assert_eq!(back.extra[&b"sdl_program"[..]], b"0");
    assert_eq!(back.rom, b"/r/a.iso");
    let mut s = parsed(PPSSPP_LAUNCH);
    s.move_to(b"HDMI-A-1");
    let back = parsed(&s.text);
    assert_eq!(back.output, b"HDMI-A-1");
    assert!(!back.extra.contains_key(&b"sdl_program"[..])); // nothing it did not say
}

#[test]
fn the_built_in_screens_connectors() {
    for name in ["DSI-1", "eDP-1", "LVDS-1", "DPI-1"] {
        assert!(built_in_connector(name), "{name}");
    }
    for name in ["HDMI-A-1", "DP-1", "DSI", ""] {
        assert!(!built_in_connector(name), "{name}");
    }
}
