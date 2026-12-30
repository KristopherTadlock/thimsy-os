// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Jack (EQ, DECISIONS.md CU-EQ-3, CU-EQ-6): the extcon jack (Android's source) read at each extcon uevent, the input
//! switch polled only while Enable EQ with Speaker Only or Multi-Volume needs it, sys.thimsy.audio.headphones written
//! on change, and THIMSY_AUDIO_EQ by the plugin on the image for the program's ABI. Also the rules.

use crate::core::NEVER;
use crate::core::module::{Env, GameInfo};
use crate::io::sys::make_fifo;
use crate::modules::jack::*;
use crate::testing::{Rig, text, uevent};

struct JackRig(Rig);

impl std::ops::Deref for JackRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.0
    }
}

impl JackRig {
    /// Not started.
    fn new() -> Self {
        Self(Rig::of(make(), r#"{"audio": {"card_index": 1}}"#))
    }

    /// With the loop's first round.
    fn begin(&self) {
        self.start();
        assert!(self.running("Jack"));
        self.host.tick();
    }

    fn headphones(&self) -> String {
        self.value(HEADPHONES_KEY)
    }

    fn event(&self, action: &str, subsystem: &str) {
        self.host.uevent(&uevent(action, subsystem, &[]));
    }

    fn extcon(&self, state: &str) {
        self.write("/sys/class/extcon/extcon0/state", state);
    }

    /// It changes, and says so.
    fn extcon_changes(&self, state: &str) {
        self.extcon(state);
        self.event("change", "extcon");
    }

    /// An ASoC jack's input node: SW_HEADPHONE_INSERT (2) and SW_MICROPHONE_INSERT (4) in its capabilities, and its
    /// state as fake hardware keeps it.
    fn switch_node(&self, state: &str) {
        self.write("/sys/class/input/event5/device/capabilities/sw", "14\n");
        let name = "/sys/class/input/event5/device/name";
        self.write(name, "rk817_ext Headphones\n");
        self.write("/dev/input/event5", state);
    }

    fn next(&self) -> i64 {
        self.host.next_deadline()
    }
}

// ---- The rules ------------------------------------------------------------------------------------------------------

#[test]
fn extcon_as_android_reads_it() {
    assert_eq!(extcon_jack(b"HEADPHONE=0\nMICROPHONE=0\n"), Some(false));
    assert_eq!(extcon_jack(b"HEADPHONE=1\nMICROPHONE=0\n"), Some(true)); // a 3-pole plug
    assert_eq!(extcon_jack(b"HEADPHONE=0\nMICROPHONE=1\n"), Some(true)); // a 4-pole headset
    assert_eq!(extcon_jack(b"MICROPHONE=1\nHEADPHONE=0"), Some(true));
    assert_eq!(extcon_jack(b"USB=1\nUSB-HOST=0\n"), None); // not a jack
    assert_eq!(extcon_jack(b"MICROPHONE=1\n"), None);
    assert_eq!(extcon_jack(b""), None);
    assert_eq!(extcon_jack(b"HEADPHONE=1\r\n"), Some(true));
}

#[test]
fn fake_switch_lines() {
    let on = |headphone, microphone| {
        Some(Switches {
            headphone,
            microphone,
        })
    };
    let headphone = parse_fake_switches(b"SW_HEADPHONE_INSERT 1\n");
    assert_eq!(headphone, on(true, false));
    let headset = parse_fake_switches(b"SW_HEADPHONE_INSERT 0\nSW_MICROPHONE_INSERT 1\n");
    assert_eq!(headset, on(false, true));
    let last_wins = parse_fake_switches(b"5:2 1\nSW_HEADPHONE_INSERT 0\n");
    assert_eq!(last_wins, on(false, false));
    assert_eq!(parse_fake_switches(b"SW_LID 1\n"), None);
}

#[test]
fn who_needs_the_key() {
    let needed = |enable: &str, speaker_only: &str, force: &str, multi_volume: &str| {
        let values = [enable, speaker_only, force, multi_volume].map(str::as_bytes);
        jack_needed(values[0], values[1], values[2], values[3])
    };
    assert!(!needed("", "", "", "")); // Enable EQ off (the default)
    assert!(needed("1", "", "", "")); // Speaker Only is on by default
    assert!(needed("on", "1", "0", ""));
    assert!(!needed("1", "0", "", "")); // every output: the jack does not matter
    assert!(!needed("1", "", "1", "")); // forced
    assert!(needed("", "", "", "1")); // Multi-Volume (AUDIO-BT)
    assert!(!needed("2", "", "", "maybe")); // neither reads as on
}

#[test]
fn plugin_per_abi() {
    let of_64 = "/usr/lib/alsa-lib/libasound_module_pcm_thimsyeq.so";
    assert_eq!(eq_plugin_for(b"aarch64"), of_64);
    assert_eq!(eq_plugin_for(b""), of_64);
    let of_32 = "/usr/lib32/alsa-lib/libasound_module_pcm_thimsyeq.so";
    assert_eq!(eq_plugin_for(b"armhf"), of_32);
}

// ---- The module -----------------------------------------------------------------------------------------------------

#[test]
fn extcon_follows_its_uevents() {
    let rig = JackRig::new();
    rig.extcon("HEADPHONE=0\nMICROPHONE=0\n");
    let usb = "/sys/class/extcon/extcon1/state";
    rig.write(usb, "USB=1\nUSB-HOST=0\n");
    rig.begin();
    assert_eq!(rig.headphones(), "0");
    assert!(rig.logged("headphone jack from extcon extcon0"));
    assert!(!rig.logged("extcon extcon1"));
    assert_eq!(rig.next(), NEVER); // an extcon needs no poll, even with the EQ on
    rig.set_key(EQ_ENABLE_KEY, "1");
    assert_eq!(rig.next(), NEVER);

    rig.extcon_changes("HEADPHONE=1\nMICROPHONE=0\n");
    assert_eq!(rig.headphones(), "1");
    assert!(rig.logged("headphones in (extcon extcon0), after an extcon uevent"));
    rig.extcon_changes("HEADPHONE=0\nMICROPHONE=1\n");
    assert_eq!(rig.headphones(), "1");
    rig.extcon_changes("HEADPHONE=0\nMICROPHONE=0\n");
    assert_eq!(rig.headphones(), "0");
    assert!(rig.logged("headphones out, after an extcon uevent"));
}

/// BOOT-1S 1.5: the modules start before Nano, which must not wait for it.
#[test]
fn the_first_look_waits_for_the_loop() {
    let rig = JackRig::new();
    rig.extcon("HEADPHONE=1\nMICROPHONE=0\n");
    rig.start();
    assert_eq!(rig.headphones(), "");
    assert!(!rig.logged("headphone jack from"));
    assert!(rig.next() <= rig.clock.get()); // due at once
    rig.event("add", "input"); // the pad's, which the first look sees anyway
    assert_eq!(rig.headphones(), "");
    rig.set_key(EQ_ENABLE_KEY, "1"); // nor does a reader's switch
    assert_eq!(rig.headphones(), "");
    rig.host.tick();
    assert_eq!(rig.headphones(), "1");
    assert!(rig.logged("headphones in (extcon extcon0), after the session started"));
    assert_eq!(rig.next(), NEVER); // once
}

#[test]
fn switch_is_polled_only_while_needed() {
    let rig = JackRig::new();
    rig.switch_node("SW_HEADPHONE_INSERT 0\nSW_MICROPHONE_INSERT 0\n");
    rig.begin();
    assert_eq!(rig.headphones(), "0");
    assert!(rig.logged("input event5 (switch, polled while needed)"));
    // Nothing reads it: no timer, so nothing runs.
    assert_eq!(rig.next(), NEVER);
    rig.switch_node("SW_HEADPHONE_INSERT 1\n");
    rig.advance(5000);
    assert_eq!(rig.headphones(), "0"); // not read: nobody needs it

    // Enable EQ (Speaker Only on by default): read at once, then every half second.
    rig.set_key(EQ_ENABLE_KEY, "1");
    assert_eq!(rig.headphones(), "1");
    assert_eq!(rig.next(), rig.clock.get() + POLL);
    rig.switch_node("SW_HEADPHONE_INSERT 0\nSW_MICROPHONE_INSERT 1\n"); // a 4-pole headset
    rig.advance(POLL);
    assert_eq!(rig.headphones(), "1");
    rig.switch_node("SW_HEADPHONE_INSERT 0\nSW_MICROPHONE_INSERT 0\n");
    rig.advance(POLL - 1);
    assert_eq!(rig.headphones(), "1"); // not yet due
    rig.advance(1);
    assert_eq!(rig.headphones(), "0");
    assert!(rig.logged("headphones out, after the poll"));

    // Speaker Only off: the EQ runs on every output, nobody needs the jack, the poll stops.
    rig.set_key(EQ_SPEAKER_ONLY_KEY, "0");
    assert_eq!(rig.next(), NEVER);
    // Multi-Volume needs it whatever the EQ does.
    rig.set_key(MULTI_VOLUME_KEY, "1");
    assert_eq!(rig.next(), rig.clock.get() + POLL);
    rig.set_key(MULTI_VOLUME_KEY, "0");
    rig.set_key(EQ_SPEAKER_ONLY_KEY, "1");
    rig.set_key(EQ_FORCE_KEY, "1");
    assert_eq!(rig.next(), NEVER);
}

#[test]
fn input_uevents_find_a_new_jack() {
    let rig = JackRig::new();
    rig.begin();
    assert!(rig.logged("no headphone jack found"));
    assert_eq!(rig.headphones(), "0");
    rig.set_key(EQ_ENABLE_KEY, "1");
    assert_eq!(rig.next(), NEVER); // nothing to poll
    rig.switch_node("SW_HEADPHONE_INSERT 1\n");
    rig.event("add", "input");
    assert_eq!(rig.headphones(), "1");
    assert_eq!(rig.next(), rig.clock.get() + POLL);
    // The node goes: no source, the key falls back to 0 and the poll stops.
    rig.remove("/sys/class/input/event5");
    rig.event("remove", "input");
    assert_eq!(rig.headphones(), "0");
    assert_eq!(rig.next(), NEVER);
}

/// The key E2E's input nodes are FIFOs: a switch node that is one is skipped, never opened.
#[test]
fn a_fifo_is_never_read() {
    let rig = JackRig::new();
    rig.write("/sys/class/input/event5/device/capabilities/sw", "4\n");
    rig.write("/dev/input/.keep", "");
    let node = rig.root().at("/dev/input/event5");
    make_fifo(&node, 0o600).expect("a FIFO");
    rig.begin();
    rig.set_key(EQ_ENABLE_KEY, "1");
    rig.advance(POLL);
    assert_eq!(rig.headphones(), "0");
}

#[test]
fn the_eq_end_follows_the_plugin_on_the_image() {
    let rig = JackRig::new();
    rig.begin();
    let nano = || {
        let mut env = Env::default();
        rig.host.nano_environment(&mut env);
        text(env.get(AUDIO_EQ_ENV))
    };
    let game = |abi: &str| {
        let mut env = Env::default();
        let game = GameInfo {
            abi: abi.into(),
            ..GameInfo::default()
        };
        rig.host.game_environment(&game, &mut env);
        text(env.get(AUDIO_EQ_ENV))
    };
    assert_eq!(nano(), "plain"); // no plugin: 30-eq.conf passes straight on
    rig.write(EQ_PLUGIN_64, "");
    assert_eq!(nano(), "plugin");
    assert_eq!(game("aarch64"), "plugin");
    assert_eq!(game("armhf"), "plain"); // no 32-bit copy yet
    rig.write(EQ_PLUGIN_32, "");
    assert_eq!(game("armhf"), "plugin");
}
