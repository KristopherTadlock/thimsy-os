// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! GameStore (ROOT-ORDERS-3): which keys a game may read, that the copy follows the store, that a program reading it as
//! a store finds the same values, and what a launch is given.

use std::os::unix::fs::PermissionsExt;

use thimsy_base::config::{ConfigStore, Roots};

use crate::core::module::{Env, GameInfo};
use crate::modules::game_store::*;
use crate::testing::{Rig, text};

const CARD: &str = "sys.thimsy.audio.card";

/// Not started.
fn new() -> Rig {
    Rig::of(make(), "{}")
}

fn started() -> Rig {
    let rig = new();
    rig.start();
    rig
}

/// The copy of a run key.
fn copy(key: &str) -> String {
    format!("{RUN_DIR}/{key}")
}

fn launch_env(rig: &Rig) -> Env {
    let mut env = Env::default();
    env.set("THIMSY_RUN_DIR", "/run/thimsy/props"); // a definition's own never stands
    rig.host.game_environment(&GameInfo::default(), &mut env);
    env
}

#[test]
fn what_runs_inside_a_game_reads() {
    for key in [
        "persist.gammaos.shader.enable",
        "sys.thimsy.shader.bundle",
        "persist.gammaos.bfi.enable",
        "persist.gammaos.bfi.mode",
        "persist.gammaos.bfi.black_floor",
        "persist.gammaos.refresh.lock",
        "persist.gammaos.refresh.rate",
        "sys.thimsy.game.package",
        "sys.gammaos.nano.app_launched",
        "sys.thimsy.audio.card",
        "sys.thimsy.audio.a2dp",
        "sys.thimsy.audio.headphones",
        "persist.sys.gammaeq.enable",
        "persist.sys.spk.eq.bass",
    ] {
        assert!(shown(key), "{key}");
    }
}

#[test]
fn no_request_no_account_no_network() {
    for key in [
        "sys.thimsy.session.request",
        "sys.thimsy.session.done",
        "sys.powerctl",
        "sys.thimsy.game.pid",
        "sys.gammaos.nano.osk_req",
        "persist.thimsy.net.proxy",
        "persist.gammaos.nano.system_name",
        "persist.gammaos.nano.ss_pass",
        "persist.gammaos.bfi",
        "persist.gammaos.shaderx",
        "persist.sys.gammaeq",
        "persist.sys.gammaeq.",
        "persist.sys.gammaeqx",
        "persist.sys.spkr.x",
        "ro.product.model",
        "",
    ] {
        assert!(!shown(key), "{key}");
    }
}

#[test]
fn start_copies_the_keys_and_only_those() {
    let rig = new();
    rig.set("persist.gammaos.shader.enable", "1");
    rig.set("persist.thimsy.net.proxy", "http://user:pass@proxy:1");
    rig.set(CARD, "1");
    rig.set("sys.thimsy.session.request", "1:poweroff");
    rig.start();
    assert!(rig.running("GameStore"));
    assert_eq!(rig.read(PERSIST_FILE), "persist.gammaos.shader.enable=1\n");
    assert_eq!(rig.read(&copy(CARD)), "1");
    assert!(!rig.exists(&copy("sys.thimsy.session.request")));
}

/// The umask is the whole process's, so this test runs itself again in one of its own with a tight one.
#[test]
fn everyone_may_read_it_and_only_its_owner_write() {
    let status = std::fs::read_to_string("/proc/self/status").expect("its status");
    if !status.contains("Umask:\t0077\n") {
        let program = std::env::current_exe().expect("this program");
        let name = "modules::tests::game_store::everyone_may_read_it_and_only_its_owner_write";
        let script = "umask 077; exec \"$0\" --exact \"$1\"";
        let again = std::process::Command::new("sh")
            .args(["-c", script])
            .args([program.as_os_str(), name.as_ref()])
            .output()
            .expect("sh");
        let said = text(&again.stdout);
        assert!(again.status.success(), "{said}");
        assert!(said.contains("1 passed"), "{said}");
        return;
    }
    let rig = new();
    rig.set(CARD, "1");
    rig.start();
    let mode = |name: &str| {
        let path = rig.root().at(name);
        let about = std::fs::metadata(thimsy_base::path(&path)).expect("a file");
        about.permissions().mode() & 0o7777
    };
    for folder in [DIR, RUN_DIR, &copy("ro")] {
        assert_eq!(mode(folder), 0o755, "{folder}");
    }
    assert_eq!(mode(PERSIST_FILE), 0o644);
    assert_eq!(mode(&copy(CARD)), 0o644);
}

#[test]
fn follows_a_change_while_the_game_plays() {
    let rig = started();
    rig.set_key(CARD, "2");
    assert_eq!(rig.read(&copy(CARD)), "2");
    rig.set_key(CARD, "");
    assert!(!rig.exists(&copy(CARD)));
    rig.set_key("persist.gammaos.bfi.enable", "1");
    rig.advance(0);
    assert_eq!(rig.read(PERSIST_FILE), "persist.gammaos.bfi.enable=1\n");
    rig.set_key("persist.gammaos.bfi.enable", "");
    rig.advance(0);
    assert_eq!(rig.read(PERSIST_FILE), "");
}

/// The EQ's switch in the Control Center and a speaker effect's slider, heard in the game being played (CU-EQ-5), and
/// written once for a preset of many keys.
#[test]
fn follows_the_equalizer_while_the_game_plays() {
    let rig = started();
    rig.set_key("persist.sys.gammaeq.enable", "1");
    rig.advance(0);
    assert_eq!(rig.read(PERSIST_FILE), "persist.sys.gammaeq.enable=1\n");
    rig.set_key("persist.sys.spk.eq.bass", "-3");
    rig.set_key("persist.sys.gammaeq.enable", "0");
    rig.advance(0);
    let both = "persist.sys.gammaeq.enable=0\npersist.sys.spk.eq.bass=-3\n";
    assert_eq!(rig.read(PERSIST_FILE), both);
    rig.set_key("persist.sys.spkr.x", "1"); // another's key: not copied
    rig.advance(0);
    assert_eq!(rig.read(PERSIST_FILE), both);
}

#[test]
fn read_as_a_store_it_gives_the_same_values() {
    let rig = new();
    let odd = "two\nlines \\ and a = sign";
    rig.set("persist.gammaos.shader.params", odd);
    rig.set("sys.thimsy.shader.bundle", "/run/thimsy/shaders/1");
    rig.start();
    let roots = Roots {
        persist_file: rig.root().at(PERSIST_FILE),
        run_dir: rig.root().at(RUN_DIR),
    };
    let game = ConfigStore::open(&roots).expect("a store"); // as thimsy-eq opens it
    let value = |key: &str| text(game.get(key.as_bytes()).unwrap_or_default());
    assert_eq!(value("persist.gammaos.shader.params"), odd);
    assert_eq!(value("sys.thimsy.shader.bundle"), "/run/thimsy/shaders/1");
}

#[test]
fn a_launch_is_given_it_with_the_newest_values() {
    let rig = started();
    // Written by Nano just before its launch request: no change was told yet.
    rig.set("persist.gammaos.refresh.rate", "120");
    rig.set("sys.thimsy.game.package", "retroarch");
    let env = launch_env(&rig);
    assert_eq!(env.get("THIMSY_RUN_DIR"), rig.root().at(RUN_DIR));
    assert_eq!(env.get("THIMSY_PERSIST_FILE"), rig.root().at(PERSIST_FILE));
    assert_eq!(rig.read(PERSIST_FILE), "persist.gammaos.refresh.rate=120\n");
    let package = copy("sys.thimsy.game.package");
    assert_eq!(rig.read(&package), "retroarch");
    rig.set("sys.thimsy.game.package", "");
    launch_env(&rig);
    assert!(!rig.exists(&package));
}

#[test]
fn what_is_written_there_never_comes_back() {
    let rig = started();
    rig.write(&copy("sys.thimsy.session.request"), "9:poweroff");
    rig.write(PERSIST_FILE, "persist.gammaos.bfi.enable=1\n");
    rig.advance(1000);
    assert_eq!(rig.value("sys.thimsy.session.request"), "");
    assert_eq!(rig.value("persist.gammaos.bfi.enable"), "");
    assert!(rig.requests.borrow().is_empty());
}
