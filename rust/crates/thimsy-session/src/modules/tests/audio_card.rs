// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The AudioCard module: the card published on every change of the key, the dock and the connectors, each game's
//! ALSA_CARD chosen at its launch, and the route mode in Nano's and each game's environment.

use crate::core::NEVER;
use crate::core::audio_route::*;
use crate::core::dual_screen::{KEY_DISPLAY_MAIN_NOW, MAIN_MONITOR, MAIN_PANEL};
use crate::core::module::{Env, GameInfo, Services};
use crate::modules::audio_card::make;
use crate::testing::{Rig, text, uevent};

/// The ARCs: HDMI card 0, the RK817 codec card 1 (board/rk3566/common/README.md).
const ARC: &str = r#"{"audio": {"card": "rk817_ext", "card_index": 1, "hdmi_card_index": 0}}"#;
const ARC_BT: &str = r#"{"bluetooth": true, "audio": {"card_index": 1, "hdmi_card_index": 0}}"#;
const HDMI_STATUS: &str = "/sys/class/drm/card0-HDMI-A-1/status";

fn rig(device: &str) -> Rig {
    let rig = Rig::of(make(), device);
    rig.write("/proc/asound/card0/id", "hdmisound\n");
    rig.write("/proc/asound/card1/id", "rk817ext\n");
    rig.write("/sys/class/drm/card0-DSI-1/status", "connected\n");
    rig.write(HDMI_STATUS, "disconnected\n");
    rig.write(ROUTE_PLUGIN_64, "");
    rig
}

fn forwarder_runs(rig: &Rig) {
    rig.write(BT_AUDIO_PID_FILE, "321\n");
    rig.write("/proc/321/comm", "thimsy-btaudio\n");
    rig.write("/proc/asound/card7/id", "ThimsyBt\n");
}

fn card(rig: &Rig) -> String {
    rig.value(KEY_AUDIO_CARD)
}

/// A uevent, then the settle time.
fn hotplug(rig: &Rig, subsystem: &str) {
    rig.host.uevent(&uevent("change", subsystem, &[]));
    rig.advance(300);
}

fn game(rig: &Rig, abi: &str) -> Env {
    rig.game_environment(&GameInfo {
        definition: b"retroarch".to_vec(),
        kind: b"retroarch".to_vec(),
        abi: abi.into(),
        ..GameInfo::default()
    })
}

fn game_card(rig: &Rig) -> String {
    text(game(rig, "aarch64").get("ALSA_CARD"))
}

fn game_route(rig: &Rig, abi: &str) -> String {
    text(game(rig, abi).get(ENV_AUDIO_ROUTE))
}

fn nano(rig: &Rig) -> Env {
    let mut env = Env::default();
    rig.host.nano_environment(&mut env);
    env
}

fn facts(rig: &Rig, cards: &AudioCards) -> AudioFacts {
    read_audio_facts(rig.store(), rig.sysfs(), cards)
}

/// The facts the session and the module both read (review: one reader, one rule).
#[test]
fn read_audio_facts_reads_the_keys_the_connectors_and_the_card() {
    let rig = rig(ARC);
    let cards = AudioCards::from_device(rig.device());
    let f = facts(&rig, &cards);
    assert_eq!(f.value, b"");
    assert!(!f.docked);
    // The DSI panel is connected, the HDMI connector is not.
    assert!(!f.hdmi_connected);
    assert_eq!(f.hdmi_card.as_deref(), Some(&b"hdmisound"[..]));
    rig.set(KEY_DISPLAY_AUDIO, "speakers");
    rig.set(KEY_DISPLAY_DOCKED, "1");
    rig.write(HDMI_STATUS, "connected\n");
    rig.remove("/proc/asound/card0");
    let f = facts(&rig, &cards);
    assert_eq!(f.value, b"speakers");
    assert!(f.docked);
    assert!(f.hdmi_connected);
    assert_eq!(f.hdmi_card, None);
    // No HDMI card in device.json: its card is not looked for.
    let none = AudioCards {
        builtin: "1".into(),
        ..AudioCards::default()
    };
    rig.write("/proc/asound/card0/id", "hdmisound\n");
    assert_eq!(facts(&rig, &none).hdmi_card, None);
}

#[test]
fn publishes_the_built_in_card_at_start() {
    let rig = rig(ARC);
    rig.start();
    assert_eq!(rig.host.names(), ["AudioCard"]);
    assert_eq!(card(&rig), "1");
    assert!(
        rig.logged("AudioCard: card 1 (no HDMI connector is connected), after the session started")
    );
    assert!(rig.host.subsystems().contains("drm"));
    assert!(rig.host.subsystems().contains("sound"));
    assert!(rig.host.watches_persist_keys());
}

#[test]
fn the_dock_and_the_key_move_the_card_at_once() {
    let rig = rig(ARC);
    rig.write(HDMI_STATUS, "connected\n");
    rig.start();
    // Connected, but Nano's picture is not on it.
    assert_eq!(card(&rig), "1");
    rig.set_key(KEY_DISPLAY_DOCKED, "1");
    assert_eq!(card(&rig), "0");
    assert!(rig.logged(
        "card 0 (Audio Output is Monitor and Nano is docked on HDMI), after sys.thimsy.display.docked changed"
    ));
    rig.set_key(KEY_DISPLAY_AUDIO, "speakers");
    assert_eq!(card(&rig), "1");
    rig.set_key(KEY_DISPLAY_AUDIO, "monitor");
    assert_eq!(card(&rig), "0");
    // Undocked: the key is cleared.
    rig.set_key(KEY_DISPLAY_DOCKED, "");
    assert_eq!(card(&rig), "1");
}

#[test]
fn a_hotplug_is_read_once_it_settles() {
    let rig = rig(ARC);
    rig.start();
    rig.set_key(KEY_DISPLAY_DOCKED, "1");
    // Docked, but the connector reads disconnected.
    assert_eq!(card(&rig), "1");
    rig.write(HDMI_STATUS, "connected\n");
    rig.host.uevent(&uevent("change", "drm", &[]));
    rig.advance(299);
    // Not yet: the burst may go on.
    assert_eq!(card(&rig), "1");
    // A second event moves the deadline.
    rig.host.uevent(&uevent("change", "drm", &[]));
    rig.advance(299);
    assert_eq!(card(&rig), "1");
    rig.advance(1);
    assert_eq!(card(&rig), "0");
    assert!(rig.logged("after a drm or sound uevent"));
    // The HDMI card goes and comes back (a sound uevent): the built-in card meanwhile.
    rig.remove("/proc/asound/card0");
    hotplug(&rig, "sound");
    assert_eq!(card(&rig), "1");
    rig.write("/proc/asound/card0/id", "hdmisound\n");
    hotplug(&rig, "sound");
    assert_eq!(card(&rig), "0");
    // A uevent of a subsystem it did not declare does not reach it.
    rig.remove("/proc/asound/card0");
    rig.host.uevent(&uevent("change", "power_supply", &[]));
    rig.advance(1000);
    assert_eq!(card(&rig), "0");
}

#[test]
fn each_game_gets_the_card_of_its_launch() {
    let rig = rig(ARC);
    rig.write(HDMI_STATUS, "connected\n");
    rig.start();
    assert_eq!(game_card(&rig), "1");
    assert_eq!(game_route(&rig, "aarch64"), "live");
    // Docked without anything else telling the module (as if the key watch were late): the launch reads the facts
    // again, so the next game plays on the monitor.
    rig.set(KEY_DISPLAY_DOCKED, "1");
    assert_eq!(game_card(&rig), "0");
    assert_eq!(card(&rig), "0");
    assert!(rig.logged("after a game starts"));
}

#[test]
fn the_route_mode_follows_the_key_and_the_plugins() {
    let rig = rig(ARC);
    rig.start();
    assert!(rig.logged("route mode live for aarch64 programs, launch for armhf ones"));
    assert_eq!(nano(&rig).get(ENV_AUDIO_ROUTE), b"live");
    // Nano's card is the session's.
    assert!(!nano(&rig).has("ALSA_CARD"));
    assert_eq!(game_route(&rig, "aarch64"), "live");
    // No 32-bit plugin.
    assert_eq!(game_route(&rig, "armhf"), "launch");
    rig.write(ROUTE_PLUGIN_32, "");
    assert_eq!(game_route(&rig, "armhf"), "live");
    // The fallback key: next-launch routing for every program.
    rig.set_key(KEY_AUDIO_ROUTE_MODE, "launch");
    assert!(rig.logged("route mode 'launch' asked"));
    assert_eq!(game_route(&rig, "aarch64"), "launch");
    assert_eq!(nano(&rig).get(ENV_AUDIO_ROUTE), b"launch");
    // An image without the plugin: "launch" whatever the key says.
    rig.set_key(KEY_AUDIO_ROUTE_MODE, "live");
    rig.remove(ROUTE_PLUGIN_64);
    assert_eq!(game_route(&rig, "aarch64"), "launch");
}

#[test]
fn a_device_without_an_hdmi_card_keeps_its_own() {
    let rig = rig(r#"{"audio": {"card_index": 1}}"#);
    rig.write(HDMI_STATUS, "connected\n");
    rig.set(KEY_DISPLAY_DOCKED, "1");
    rig.start();
    assert_eq!(card(&rig), "1");
    assert!(rig.logged("device.json names no HDMI sound card"));
    hotplug(&rig, "drm");
    assert_eq!(card(&rig), "1");
}

#[test]
fn read_audio_facts_reads_the_bluetooth_forwarder() {
    let rig = rig(ARC_BT);
    let cards = AudioCards::from_device(rig.device());
    assert_eq!(cards.bt.as_deref(), Some("7"));
    let f = facts(&rig, &cards);
    assert!(!f.bt_sink);
    // Not looked for while no sink is connected.
    assert!(!f.bt_forwarder);
    rig.set(KEY_BT_AUDIO, "1");
    let f = facts(&rig, &cards);
    assert!(f.bt_sink);
    assert!(!f.bt_forwarder);
    assert!(!f.bt_card_found);
    forwarder_runs(&rig);
    let f = facts(&rig, &cards);
    assert!(f.bt_forwarder);
    assert!(f.bt_card_found);
    // A reused pid (another program now) and another card at 7 do not count.
    rig.write("/proc/321/comm", "sleep\n");
    rig.write("/proc/asound/card7/id", "Loopback\n");
    let f = facts(&rig, &cards);
    assert!(!f.bt_forwarder);
    assert!(!f.bt_card_found);
    rig.write("/proc/321/comm", "thimsy-btaudio\n");
    for bad in ["", "0\n", "x1\n", "12345678901\n"] {
        rig.write(BT_AUDIO_PID_FILE, bad);
        assert!(!facts(&rig, &cards).bt_forwarder, "{bad}");
    }
}

#[test]
fn a_bluetooth_sink_moves_the_card_and_each_game() {
    let rig = rig(ARC_BT);
    forwarder_runs(&rig);
    rig.start();
    assert_eq!(card(&rig), "1");
    // thimsy-btaudio: a sink connected, and it forwards.
    rig.set_key(KEY_BT_AUDIO, "1");
    assert_eq!(card(&rig), "7");
    assert!(
        rig.logged("card 7 (a Bluetooth sink is connected), after sys.thimsy.audio.a2dp changed")
    );
    assert_eq!(game_card(&rig), "7");
    // Audio Output and the dock do not take it off the sink.
    rig.write(HDMI_STATUS, "connected\n");
    rig.set_key(KEY_DISPLAY_DOCKED, "1");
    assert_eq!(card(&rig), "7");
    // The sink goes: back to the wired rule (docked on HDMI now).
    rig.set_key(KEY_BT_AUDIO, "");
    assert_eq!(card(&rig), "0");
}

/// Dual Screen: sys.thimsy.display.docked is "0" (core/display_route.rs), but the main screen has the game. Audio
/// Output's default plays on the monitor while that is the main screen. With the built-in screen as the main one the
/// monitor is dark beside a game (CU-DUAL-12): the sound stays on the handheld.
#[test]
fn dual_screen_plays_on_the_main_screen() {
    let rig = rig(ARC);
    rig.write(HDMI_STATUS, "connected\n");
    rig.set(KEY_DISPLAY_DOCKED, "0");
    rig.start();
    // Connected, but no picture on it.
    assert_eq!(card(&rig), "1");
    rig.set_key(KEY_DISPLAY_MAIN_NOW, MAIN_MONITOR);
    assert_eq!(card(&rig), "0");
    assert!(rig.logged("HDMI is Dual Screen's main screen"));
    assert_eq!(game_card(&rig), "0");
    rig.set_key(KEY_DISPLAY_MAIN_NOW, MAIN_PANEL);
    assert_eq!(card(&rig), "1");
    assert_eq!(game_card(&rig), "1");
    rig.set_key(KEY_DISPLAY_MAIN_NOW, MAIN_MONITOR);
    assert_eq!(card(&rig), "0");
    rig.set_key(KEY_DISPLAY_AUDIO, "speakers");
    assert_eq!(card(&rig), "1");
    rig.set_key(KEY_DISPLAY_AUDIO, "monitor");
    assert_eq!(card(&rig), "0");
    // The monitor is unplugged during a game: the arrangement stays the game's, the sound comes back.
    rig.write(HDMI_STATUS, "disconnected\n");
    hotplug(&rig, "drm");
    assert_eq!(card(&rig), "1");
    rig.write(HDMI_STATUS, "connected\n");
    hotplug(&rig, "drm");
    assert_eq!(card(&rig), "0");
    // No longer arranged.
    rig.set_key(KEY_DISPLAY_MAIN_NOW, "");
    assert_eq!(card(&rig), "1");
}

/// thimsy-btaudio dies and its key stays "1": no key and no uevent says so, only the 5 s check.
#[test]
fn a_dead_bluetooth_forwarder_gives_the_sound_back() {
    let rig = rig(ARC_BT);
    forwarder_runs(&rig);
    rig.start();
    rig.set_key(KEY_BT_AUDIO, "1");
    assert_eq!(card(&rig), "7");
    rig.advance(5000);
    // Alive: the sound stays, and the check goes on.
    assert_eq!(card(&rig), "7");
    rig.remove("/proc/321");
    rig.advance(5000);
    assert_eq!(card(&rig), "1");
    assert!(rig.logged("after the Bluetooth forwarder check"));
    // Started again with the key still "1": it gets the sound back the same way.
    rig.write(BT_AUDIO_PID_FILE, "400\n");
    rig.write("/proc/400/comm", "thimsy-btaudio\n");
    rig.advance(5000);
    assert_eq!(card(&rig), "7");
    // No sink: no check, so an idle handheld is not woken for it.
    rig.set_key(KEY_BT_AUDIO, "");
    assert_eq!(card(&rig), "1");
    assert_eq!(rig.host.next_deadline(), NEVER);
}

/// Nano starts after a dock the module has not heard of yet: the key names the card Nano is given.
#[test]
fn nanos_start_publishes_the_card_of_that_moment() {
    let rig = rig(ARC);
    rig.write(HDMI_STATUS, "connected\n");
    rig.start();
    assert_eq!(card(&rig), "1");
    rig.set(KEY_DISPLAY_DOCKED, "1");
    nano(&rig);
    assert_eq!(card(&rig), "0");
    assert!(rig.logged("after Nano starts"));
}
