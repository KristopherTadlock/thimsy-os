// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! External Display > Audio Output: the card rule (W38-audio). modules/tests/audio_card.rs has the module's tests.

use crate::core::audio_route::*;
use crate::testing::text;
use thimsy_base::json::{self, Value};

/// The ARCs' cards (board/rk3566/common/README.md): HDMI card 0, the RK817 codec card 1.
fn arc() -> AudioCards {
    AudioCards {
        builtin: "1".into(),
        hdmi: Some("0".into()),
        ..AudioCards::default()
    }
}

fn docked(value: &str) -> AudioFacts {
    AudioFacts {
        value: value.into(),
        hdmi_connected: true,
        docked: true,
        hdmi_card: Some(b"hdmisound".to_vec()),
        ..AudioFacts::default()
    }
}

fn to_hdmi(route: &AudioRoute) -> bool {
    route.out == AudioOut::Hdmi
}

fn cards_of(device: &str) -> AudioCards {
    let device = json::parse(device.as_bytes(), Default::default());
    AudioCards::from_device(&device.expect("device.json"))
}

#[test]
fn monitor_is_the_default_and_any_other_value() {
    // Android's GammaosMonitorAudio: unset, empty, unknown and "monitor" all play on the monitor.
    for value in ["monitor", "", "tv", "Monitor", "speaker"] {
        let route = choose_audio_route(&arc(), &docked(value));
        assert!(to_hdmi(&route), "{value}");
        assert_eq!(route.card, "0", "{value}");
    }
}

#[test]
fn speakers_keeps_the_built_in_card() {
    let route = choose_audio_route(&arc(), &docked("speakers"));
    assert!(!to_hdmi(&route));
    assert_eq!(route.card, "1");
    assert!(route.why.contains("Built-in Speakers"));
    // Trimmed as Android's value.trim() (GammaosMonitorAudioCheck pins the first two).
    for value in [" speakers", "speakers\n", "\tspeakers\r\n"] {
        let route = choose_audio_route(&arc(), &docked(value));
        assert!(!to_hdmi(&route), "{value}");
        assert_eq!(route.card, "1", "{value}");
    }
}

#[test]
fn a_monitor_with_no_picture_gets_no_sound() {
    // HDMI connected, but Linux does not show Nano there: the built-in card.
    let mut facts = docked("monitor");
    facts.docked = false;
    let route = choose_audio_route(&arc(), &facts);
    assert!(!to_hdmi(&route));
    assert_eq!(route.card, "1");
    assert!(route.why.contains("no picture"));
}

#[test]
fn trims_like_java() {
    assert_eq!(trim_like_java(b" \t speakers \r\n"), b"speakers");
    assert_eq!(trim_like_java(b"\x01speakers\x1f"), b"speakers");
    assert_eq!(trim_like_java(b"spea kers"), b"spea kers");
    assert_eq!(trim_like_java(b"  "), b"");
    assert_eq!(trim_like_java(b""), b"");
}

#[test]
fn no_monitor_means_the_built_in_card() {
    let mut facts = docked("monitor");
    facts.hdmi_connected = false;
    let route = choose_audio_route(&arc(), &facts);
    assert!(!to_hdmi(&route));
    assert_eq!(route.card, "1");
    assert!(route.why.contains("connected"));
}

#[test]
fn a_device_without_an_hdmi_card_always_uses_its_own() {
    let mut cards = arc();
    cards.hdmi = None;
    assert_eq!(choose_audio_route(&cards, &docked("monitor")).card, "1");
    // A device.json naming the built-in card as the HDMI one is no HDMI card.
    cards.hdmi = Some("1".into());
    let route = choose_audio_route(&cards, &docked("monitor"));
    assert!(!to_hdmi(&route));
    assert_eq!(route.card, "1");
    // No card_index at all: card 0, as the session and D20sound default.
    let mut none = AudioCards::default();
    assert_eq!(choose_audio_route(&none, &docked("monitor")).card, "0");
    none.builtin.clear();
    assert_eq!(choose_audio_route(&none, &docked("speakers")).card, "0");
}

#[test]
fn an_hdmi_card_that_is_not_there_falls_back() {
    let mut facts = docked("monitor");
    facts.hdmi_card = None;
    let route = choose_audio_route(&arc(), &facts);
    assert!(!to_hdmi(&route));
    assert_eq!(route.card, "1");
    assert!(route.why.contains("not there"));
}

#[test]
fn a_named_hdmi_card_must_match_its_id() {
    let mut cards = arc();
    cards.hdmi_name = b"hdmi_sound".to_vec();
    assert!(to_hdmi(&choose_audio_route(&cards, &docked("monitor"))));
    let mut facts = docked("monitor");
    // The order differs on this kernel.
    facts.hdmi_card = Some(b"rk817ext".to_vec());
    let route = choose_audio_route(&cards, &facts);
    assert!(!to_hdmi(&route));
    assert_eq!(route.card, "1");
    assert!(route.why.contains("rk817ext"));
    // Its id cannot be read.
    facts.hdmi_card = Some(Vec::new());
    assert!(!to_hdmi(&choose_audio_route(&cards, &facts)));
    // Without a name, the index alone decides.
    cards.hdmi_name.clear();
    assert!(to_hdmi(&choose_audio_route(&cards, &facts)));
}

#[test]
fn hdmi_connector_names() {
    for name in ["card0-HDMI-A-1", "card1-HDMI-A-2"] {
        assert!(is_hdmi_connector(name.as_bytes()), "{name}");
    }
    for name in [
        "card0",
        "card0-DSI-1",
        "card0-eDP-1",
        "card0-DP-1",
        "renderD128",
        "version",
        "card0-",
        "",
    ] {
        assert!(!is_hdmi_connector(name.as_bytes()), "{name}");
    }
}

#[test]
fn connector_status() {
    assert!(connector_connected(b"connected"));
    assert!(connector_connected(b"connected\n"));
    assert!(!connector_connected(b"disconnected"));
    assert!(!connector_connected(b"unknown"));
    assert!(!connector_connected(b""));
}

#[test]
fn alsa_card_ids() {
    for (name, id) in [
        ("rk817_ext", "rk817ext"),
        ("hdmi-sound", "hdmisound"),
        ("HDMI", "HDMI"),
        ("a_very-long_card_name_indeed", "averylongcardna"),
        ("", ""),
    ] {
        assert_eq!(alsa_card_id(name.as_bytes()), id.as_bytes(), "{name}");
    }
}

#[test]
fn cards_from_device_json() {
    let cards = cards_of(
        r#"{"audio": {"card": "rk817_ext", "card_index": 1, "hdmi_card_index": 0, "hdmi_card": "hdmi_sound"}}"#,
    );
    assert_eq!(cards.builtin, "1");
    assert_eq!(cards.hdmi.as_deref(), Some("0"));
    assert_eq!(cards.hdmi_name, b"hdmi_sound");
    // No audio block: card 0 and no HDMI card; a negative index is none.
    let cards = cards_of(r#"{"audio": {"hdmi_card_index": -1}}"#);
    assert_eq!(cards.builtin, "0");
    assert_eq!(cards.hdmi, None);
    assert_eq!(AudioCards::from_device(&Value::Null).builtin, "0");
}

#[test]
fn route_mode() {
    use RouteMode::{Launch, Live};
    // Unset: the default.
    assert_eq!(RouteMode::from_value(b""), Live);
    assert_eq!(RouteMode::from_value(b"live"), Live);
    assert_eq!(RouteMode::from_value(b"launch"), Launch);
    assert_eq!(RouteMode::from_value(b" launch\n"), Launch);
    // As the key's other values: exact.
    assert_eq!(RouteMode::from_value(b"Launch"), Live);
    assert_eq!(Live.name(), "live");
    assert_eq!(Launch.name(), "launch");
    // No routing plugin for the program's ABI: "launch", whatever the key says.
    assert_eq!(Live.effective(true), Live);
    assert_eq!(Live.effective(false), Launch);
    assert_eq!(Launch.effective(true), Launch);
    assert_eq!(route_plugin_for(b"armhf"), ROUTE_PLUGIN_32);
    assert_eq!(route_plugin_for(b"aarch64"), ROUTE_PLUGIN_64);
    assert_eq!(route_plugin_for(b""), ROUTE_PLUGIN_64);
}

// ---- AUDIO-BT: the Bluetooth output and a volume per output ---------------------------------------------------------

fn arc_bt() -> AudioCards {
    AudioCards {
        bt: Some("7".into()),
        ..arc()
    }
}

fn bt_connected(facts: AudioFacts) -> AudioFacts {
    AudioFacts {
        bt_sink: true,
        bt_forwarder: true,
        bt_card_found: true,
        ..facts
    }
}

#[test]
fn a_connected_bluetooth_sink_comes_first() {
    // Android's audio policy: a connected A2DP sink before the speaker and HDMI, whatever Audio Output says.
    for value in ["monitor", "speakers"] {
        let route = choose_audio_route(&arc_bt(), &bt_connected(docked(value)));
        assert_eq!(route.out, AudioOut::Bluetooth, "{value}");
        assert_eq!(route.card, "7", "{value}");
        assert_eq!(route.why, "a Bluetooth sink is connected", "{value}");
    }
    let undocked = bt_connected(AudioFacts::default());
    assert_eq!(choose_audio_route(&arc_bt(), &undocked).card, "7");
    // No sink: the wired rule, unchanged.
    assert!(to_hdmi(&choose_audio_route(&arc_bt(), &docked("monitor"))));
}

#[test]
fn a_bluetooth_sink_needs_the_forwarder_and_the_loopback_card() {
    let mut facts = bt_connected(docked("monitor"));
    // thimsy-btaudio died: its key is stale.
    facts.bt_forwarder = false;
    let route = choose_audio_route(&arc_bt(), &facts);
    assert!(to_hdmi(&route));
    assert_eq!(
        route.why,
        "Bluetooth sink not used (thimsy-btaudio is not running); Audio Output is Monitor and Nano is docked on HDMI"
    );
    let mut facts = bt_connected(docked("speakers"));
    // snd-aloop is not loaded, or another card is at 7.
    facts.bt_card_found = false;
    let route = choose_audio_route(&arc_bt(), &facts);
    assert_eq!(route.card, "1");
    assert!(route.why.contains("card 7 is not ThimsyBt"));
    // A device without Bluetooth has no Bluetooth card.
    let route = choose_audio_route(&arc(), &bt_connected(docked("speakers")));
    assert_eq!(route.out, AudioOut::Builtin);
    assert!(
        route
            .why
            .contains("this device has no Bluetooth sound card")
    );
}

#[test]
fn the_bluetooth_card_from_device_json() {
    for (device, card) in [
        // Bluetooth: card 7 unless device.json names another.
        (
            r#"{"bluetooth": true, "audio": {"card_index": 1, "hdmi_card_index": 0}}"#,
            Some("7"),
        ),
        (
            r#"{"bluetooth": true, "audio": {"card_index": 0, "bt_card_index": 5}}"#,
            Some("5"),
        ),
        // Past card 7 (20-route.conf has no dmix key for it), or a card that is already in use: none.
        (
            r#"{"bluetooth": true, "audio": {"card_index": 0, "bt_card_index": 8}}"#,
            None,
        ),
        (r#"{"bluetooth": true, "audio": {"card_index": 7}}"#, None),
        (
            r#"{"bluetooth": true, "audio": {"card_index": 0, "hdmi_card_index": 7}}"#,
            None,
        ),
        // No Bluetooth (or false): none.
        (r#"{"audio": {"card_index": 1}}"#, None),
        (
            r#"{"bluetooth": false, "audio": {"bt_card_index": 5}}"#,
            None,
        ),
    ] {
        assert_eq!(cards_of(device).bt.as_deref(), card, "{device}");
    }
}

#[test]
fn the_output_that_plays_now() {
    // Built-in 1, HDMI 0, Bluetooth 7.
    let cards = arc_bt();
    for (card, headphones, output) in [
        ("1", "", VolumeOutput::Speaker),
        ("1", "0", VolumeOutput::Speaker),
        ("1", "1", VolumeOutput::Headphones),
        ("0", "1", VolumeOutput::Hdmi),
        ("7", "1", VolumeOutput::Bluetooth),
        // No card published yet.
        ("", "", VolumeOutput::Speaker),
    ] {
        let now = volume_output_for(card.as_bytes(), &cards, headphones.as_bytes());
        assert_eq!(now, output, "{card} {headphones}");
    }
    // A device whose HDMI card is the built-in one: that card is the speaker.
    let same = AudioCards {
        hdmi: Some("0".into()),
        ..AudioCards::default()
    };
    assert_eq!(volume_output_for(b"0", &same, b""), VolumeOutput::Speaker);
    // No Bluetooth card: card 7 is just another card.
    assert_eq!(volume_output_for(b"7", &arc(), b""), VolumeOutput::Speaker);
    assert_eq!(VolumeOutput::Speaker.name(), "speaker");
    assert_eq!(VolumeOutput::Headphones.name(), "headphones");
    assert_eq!(VolumeOutput::Hdmi.name(), "hdmi");
    assert_eq!(VolumeOutput::Bluetooth.name(), "a2dp");
}

#[test]
fn multi_volume_keeps_a_level_per_output() {
    // Android's boolean rule for persist.gammaos.audio.multivolume (the menu writes true/false).
    for (value, default, is) in [
        ("true", false, true),
        ("1", false, true),
        ("false", true, false),
        ("0", true, false),
        ("", false, false),
        // Exact case: the default.
        ("TRUE", true, true),
        ("TRUE", false, false),
        // The rest of the rule (the Jack module reads Enable EQ, Speaker Only and Force with it too).
        ("y", false, true),
        ("yes", false, true),
        ("on", false, true),
        ("n", true, false),
        ("no", true, false),
        ("off", true, false),
        // Any other one char: the default.
        ("x", true, true),
        ("x", false, false),
    ] {
        assert_eq!(android_bool(value.as_bytes(), default), is, "{value}");
    }
    use VolumeOutput::*;
    // Off: one level for every output. On: each its own.
    for (output, own) in [
        (Speaker, "persist.thimsy.audio.volume.speaker"),
        (Headphones, "persist.thimsy.audio.volume.headphones"),
        (Hdmi, "persist.thimsy.audio.volume.hdmi"),
        (Bluetooth, "persist.thimsy.audio.volume.a2dp"),
    ] {
        assert_eq!(volume_key_for(output, false), "persist.thimsy.audio.volume");
        assert_eq!(volume_key_for(output, true), own);
    }
    // An output's own level, else the shared one, else the fallback.
    for (own, shared, fallback, level) in [
        ("35", "60", 50, 35),
        ("", "60", 50, 60),
        ("", "", 50, 50),
        ("0", "60", 50, 0),
        ("100", "", 50, 100),
        ("101", "x", 50, 50),
        ("-5", "", 50, 50),
        (" 40\n", "", 50, 40),
        ("", "", 140, 100),
    ] {
        let now = volume_level_from(own.as_bytes(), shared.as_bytes(), fallback);
        assert_eq!(now, level, "{own:?} {shared:?}");
    }
}

#[test]
fn turning_multi_volume_on_or_off_keeps_the_level_that_plays() {
    // Off: headphones at 20 do not jump to the shared 60. On: the speaker's older level stays away.
    assert!(volume_level_stays(
        KEY_VOLUME_HEADPHONES,
        KEY_SHARED_VOLUME,
        false
    ));
    assert!(volume_level_stays(
        KEY_SHARED_VOLUME,
        KEY_VOLUME_SPEAKER,
        false
    ));
    for (was, now, other_mixer) in [
        // Another output while it is on: that output's own level.
        (KEY_VOLUME_SPEAKER, KEY_VOLUME_HEADPHONES, false),
        (KEY_VOLUME_SPEAKER, KEY_VOLUME_A2DP, true),
        // Another output while it is off: the shared level, whose key stays.
        (KEY_SHARED_VOLUME, KEY_SHARED_VOLUME, false),
        (KEY_SHARED_VOLUME, KEY_SHARED_VOLUME, true),
        // Bluetooth headphones come or go as the switch changes: the level is for another device.
        (KEY_SHARED_VOLUME, KEY_VOLUME_A2DP, true),
        (KEY_VOLUME_A2DP, KEY_SHARED_VOLUME, true),
    ] {
        assert!(!volume_level_stays(was, now, other_mixer), "{was} {now}");
    }
}

#[test]
fn the_level_is_set_once_after_the_mixer_is_restored() {
    let due = |restore: &str, over| volume_due_after_restore(restore.as_bytes(), over);
    // Multi-Volume off, or set already: what plays is not touched, at the end of the deferred services too.
    assert!(!due("", false));
    assert!(!due("", true));
    // D20sound has yet to restore the mixer: a level set now would be lost.
    assert!(!due(RESTORE_OWN, false));
    assert!(due(RESTORE_LOWEST, false));
    // D20sound could not say so: at the end of the deferred services all the same.
    assert!(due(RESTORE_OWN, true));
}

#[test]
fn each_outputs_mixer() {
    let cards = arc_bt();
    let argv = |amixer: &str, output, control: &str, level| {
        let mixer = volume_mixer_for(output, &cards, control.as_bytes());
        let argv = amixer_argv(amixer.as_bytes(), &mixer, level);
        argv.iter().map(text).collect::<Vec<_>>().join(" ")
    };
    use VolumeOutput::*;
    for output in [Speaker, Headphones, Hdmi] {
        // The built-in card's control, also for HDMI (W38-audio-3).
        assert_eq!(
            argv("/usr/bin/amixer", output, "Master", 45),
            "/usr/bin/amixer -q -c 1 -M sset Master playback 45%"
        );
    }
    assert_eq!(
        argv("amixer", Bluetooth, "Master", 30),
        "amixer -q -D bluealsa:DEV=00:00:00:00:00:00 sset A2DP 30%"
    );
    assert_eq!(volume_mixer_for(Speaker, &cards, b"").control, b"Master");
    assert!(argv("amixer", Speaker, "DAC", 140).ends_with(" 100%"));
}

#[test]
fn routable_cards() {
    for card in ["0", "1", "7"] {
        assert!(routable_card(card), "{card}");
    }
    for card in ["8", "10", "", " 1", "-1", "hdmisound"] {
        assert!(!routable_card(card), "{card}");
    }
}
