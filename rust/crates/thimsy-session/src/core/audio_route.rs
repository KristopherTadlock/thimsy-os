// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! External Display > Audio Output (FEATURE-GAPS D-8; DECISIONS.md W37-docs-3, W38-audio, CU-AUDIO-ROUTE): the sound
//! card the session chooses. The session gives it to Nano as ALSA_CARD at each Nano start; the AudioCard module
//! (modules/audio_card.rs) publishes it as sys.thimsy.audio.card on every change and gives it to each game as
//! ALSA_CARD. The rule is pure: [`read_audio_facts`] reads the keys, the connectors and the HDMI card for both callers,
//! so they follow one rule.
//!
//! ```text
//! persist.gammaos.display.audio
//!   "speakers"                  the built-in card;
//!   "monitor" (the default), unset, or any other value
//!                               the HDMI card when an HDMI connector reads "connected", the monitor has the picture
//!                               (sys.thimsy.display.docked is "1", or it is Dual Screen's main screen) and the HDMI
//!                               card device.json names is there; else the built-in card.
//! ```
//!
//! A connected Bluetooth sink comes first (AUDIO-BT, below): its loopback card, whatever the key says.
//!
//! The same rule as Android's GammaosMonitorAudio.register(present, value): only "speakers" keeps the sound off a
//! monitor in the display arrangement, and the value is trimmed first ([`trim_like_java`]), so " speakers" and
//! "speakers\n" are Built-in Speakers too. A connected monitor counts only while Nano and the games show on it: Docked
//! (the DisplayRoute module sets the key, DISP-OUT; W38-audio-7, CU-DISP-OUT-10), or Dual Screen with the monitor as
//! the main screen (the DualScreen module's sys.gammaos.display.main_now reads "monitor"; .docked is "0" then). With
//! the built-in screen as the main one the sound stays on the handheld, unlike Android: the monitor is dark beside a
//! game until the Quick Menu opens there (CU-DUAL-12), and HDMI carries no sound without a picture. device.json's
//! audio.card_index is the built-in card (0 without one); audio.hdmi_card_index the HDMI card (none without one: such a
//! device always uses the built-in card), and audio.hdmi_card, when given, the card's name, which
//! /proc/asound/card<N>/id must match.

use thimsy_base::config::ConfigStore;
use thimsy_base::json::Value;
use thimsy_base::show;

use super::bytes::whole_number;
use super::dual_screen::{KEY_DISPLAY_MAIN_NOW, MAIN_MONITOR};
use crate::io::sysfs::{Sysfs, text};

pub const KEY_DISPLAY_AUDIO: &str = "persist.gammaos.display.audio";
/// "1" while Nano shows its picture on the HDMI monitor (Docked, FEATURE-GAPS D-2): the DisplayRoute module's.
pub const KEY_DISPLAY_DOCKED: &str = "sys.thimsy.display.docked";

/// device.json's audio cards.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AudioCards {
    /// audio.card_index
    pub builtin: String,
    /// audio.hdmi_card_index; None when device.json names none
    pub hdmi: Option<String>,
    /// audio.hdmi_card (a card name); empty when it is not given
    pub hdmi_name: Vec<u8>,
    /// The Bluetooth output's loopback card (AUDIO-BT, below): audio.bt_card_index, else [`DEFAULT_BT_CARD`] on a
    /// device whose device.json says `"bluetooth": true`; None otherwise, or when it is the built-in or the HDMI card.
    pub bt: Option<String>,
}

impl Default for AudioCards {
    fn default() -> Self {
        Self {
            builtin: "0".into(),
            hdmi: None,
            hdmi_name: Vec::new(),
            bt: None,
        }
    }
}

impl AudioCards {
    /// device.json's (audio.card_index, audio.hdmi_card_index, audio.hdmi_card; with `"bluetooth": true`,
    /// audio.bt_card_index or [`DEFAULT_BT_CARD`]). The session and the AudioCard module both read them through this.
    pub fn from_device(device: &Value) -> Self {
        let audio = &device["audio"];
        let index = |name| audio[name].as_int();
        let builtin = index("card_index").unwrap_or(0).to_string();
        let hdmi = index("hdmi_card_index").filter(|n| *n >= 0);
        let hdmi = hdmi.map(|n| n.to_string());
        // AUDIO-BT: the loopback card D35bluetooth loads, on a device with Bluetooth only. A card that is already the
        // built-in or the HDMI one would mix the outputs: no Bluetooth card then.
        let bt = index("bt_card_index").unwrap_or(DEFAULT_BT_CARD);
        let bt = Some(bt.to_string()).filter(|card| {
            device["bluetooth"].as_bool(false)
                && (0..=MAX_ROUTE_CARD).contains(&bt)
                && *card != builtin
                && Some(card) != hdmi.as_ref()
        });
        Self {
            builtin,
            hdmi,
            hdmi_name: audio["hdmi_card"].as_bytes().unwrap_or_default().to_vec(),
            bt,
        }
    }

    fn builtin(&self) -> &str {
        if self.builtin.is_empty() {
            "0"
        } else {
            &self.builtin
        }
    }
}

/// What the session saw at this start.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct AudioFacts {
    /// persist.gammaos.display.audio
    pub value: Vec<u8>,
    /// An HDMI connector's status reads "connected"
    pub hdmi_connected: bool,
    /// sys.thimsy.display.docked is "1": the monitor shows Nano
    pub docked: bool,
    /// Arranged as Dual Screen with the monitor as the main screen
    pub dual_monitor: bool,
    /// The HDMI card's id, where /proc/asound/card<hdmi> exists: its id file's first line, empty when that cannot be
    /// read
    pub hdmi_card: Option<Vec<u8>>,
    /// AUDIO-BT: a Bluetooth sink is connected and thimsy-btaudio forwards to it (sys.thimsy.audio.a2dp is "1")
    pub bt_sink: bool,
    /// /run/thimsy-btaudio.pid names a running thimsy-btaudio
    pub bt_forwarder: bool,
    /// /proc/asound/card<bt>/id is [`BT_CARD_ID`]
    pub bt_card_found: bool,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AudioOut {
    Builtin,
    Hdmi,
    Bluetooth,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AudioRoute {
    pub out: AudioOut,
    /// The ALSA_CARD value
    pub card: String,
    /// One line for the session's log
    pub why: String,
}

pub fn choose_audio_route(cards: &AudioCards, facts: &AudioFacts) -> AudioRoute {
    if !facts.bt_sink {
        return wired_route(cards, facts);
    }
    let refusal = match &cards.bt {
        None => "this device has no Bluetooth sound card".into(),
        Some(_) if !facts.bt_forwarder => "thimsy-btaudio is not running".into(),
        Some(card) if !facts.bt_card_found => format!("card {card} is not {BT_CARD_ID}"),
        Some(card) => {
            return AudioRoute {
                out: AudioOut::Bluetooth,
                card: card.clone(),
                why: "a Bluetooth sink is connected".into(),
            };
        }
    };
    let mut route = wired_route(cards, facts);
    route.why = format!("Bluetooth sink not used ({refusal}); {}", route.why);
    route
}

/// External Display > Audio Output's rule (W38-audio): the built-in card or the HDMI card.
fn wired_route(cards: &AudioCards, facts: &AudioFacts) -> AudioRoute {
    match hdmi_card(cards, facts) {
        Ok(card) => AudioRoute {
            out: AudioOut::Hdmi,
            card: card.into(),
            why: if facts.docked {
                "Audio Output is Monitor and Nano is docked on HDMI".into()
            } else {
                "Audio Output is Monitor and HDMI is Dual Screen's main screen".into()
            },
        },
        Err(why) => AudioRoute {
            out: AudioOut::Builtin,
            card: cards.builtin().into(),
            why,
        },
    }
}

/// The HDMI card, or why the sound does not go to it.
fn hdmi_card<'a>(cards: &'a AudioCards, facts: &AudioFacts) -> Result<&'a str, String> {
    if trim_like_java(&facts.value) == b"speakers" {
        return Err("Audio Output is Built-in Speakers".into());
    }
    if !facts.hdmi_connected {
        return Err("no HDMI connector is connected".into());
    }
    if !facts.docked && !facts.dual_monitor {
        return Err("the HDMI monitor shows no picture from Nano (Docked, D-2)".into());
    }
    let Some(card) = &cards.hdmi else {
        return Err("device.json names no HDMI sound card".into());
    };
    if *card == cards.builtin {
        return Err("device.json's HDMI sound card is the built-in one".into());
    }
    let Some(id) = &facts.hdmi_card else {
        return Err(format!("HDMI sound card {card} is not there"));
    };
    if !cards.hdmi_name.is_empty() && *id != alsa_card_id(&cards.hdmi_name) {
        return Err(format!(
            "card {card} is '{}', not device.json's HDMI card {}",
            show(id),
            show(&cards.hdmi_name)
        ));
    }
    Ok(card)
}

/// Java's String.trim(), as Android's GammaosMonitorAudio reads the value: every char <= ' ' cut from both ends.
pub fn trim_like_java(value: &[u8]) -> &[u8] {
    let kept = |c: &u8| *c > b' ';
    match (value.iter().position(kept), value.iter().rposition(kept)) {
        (Some(first), Some(last)) => &value[first..=last],
        _ => b"",
    }
}

/// A /sys/class/drm entry that is an HDMI connector ("card0-HDMI-A-1"), not a card ("card0") or another connector
/// ("card0-DSI-1", "card0-eDP-1", "card0-DP-1").
pub fn is_hdmi_connector(name: &[u8]) -> bool {
    // card<N>-<type>-<n>: the connector type follows the first '-'.
    let dash = name.iter().position(|c| *c == b'-');
    name.starts_with(b"card") && dash.is_some_and(|i| name[i + 1..].starts_with(b"HDMI-"))
}

/// A connector's status file: "connected" (any trailing whitespace ignored). "disconnected" and "unknown" are not.
pub fn connector_connected(status: &[u8]) -> bool {
    let blank = |c: &u8| matches!(c, b'\n' | b'\r' | b' ' | b'\t');
    let end = status
        .iter()
        .rposition(|c| !blank(c))
        .map_or(0, |last| last + 1);
    status[..end] == *b"connected"
}

/// The id the kernel makes of a card name, as D20sound's alsa_id: its letters and digits only, at most 15 ("rk817_ext"
/// is "rk817ext").
pub fn alsa_card_id(name: &[u8]) -> Vec<u8> {
    let kept = name.iter().filter(|c| c.is_ascii_alphanumeric());
    kept.take(15).copied().collect()
}

/// The facts the rule needs, read now: persist.gammaos.display.audio, sys.thimsy.display.docked and
/// sys.gammaos.display.main_now from the store, the HDMI connectors' status under /sys/class/drm, and
/// /proc/asound/card<hdmi> and its id; while sys.thimsy.audio.a2dp is "1", also thimsy-btaudio's pidfile and
/// /proc/<pid>/comm, and the Bluetooth card's id. The session and the AudioCard module both call it.
pub fn read_audio_facts(store: &ConfigStore, fs: &Sysfs, cards: &AudioCards) -> AudioFacts {
    let get = |key: &str| store.get(key.as_bytes()).unwrap_or_default();
    let connected = |entry: &Vec<u8>| {
        is_hdmi_connector(entry)
            && fs
                .read_line(text([b"/sys/class/drm/", entry, b"/status"]))
                .is_some_and(|status| connector_connected(&status))
    };
    let mut facts = AudioFacts {
        value: get(KEY_DISPLAY_AUDIO),
        docked: get(KEY_DISPLAY_DOCKED) == b"1",
        dual_monitor: get(KEY_DISPLAY_MAIN_NOW) == MAIN_MONITOR.as_bytes(),
        hdmi_connected: fs.list("/sys/class/drm").iter().any(connected),
        bt_sink: get(KEY_BT_AUDIO) == b"1",
        ..AudioFacts::default()
    };
    if let Some(card) = &cards.hdmi {
        let folder = format!("/proc/asound/card{card}");
        let id = || {
            fs.read_line(format!("{folder}/id").as_bytes())
                .unwrap_or_default()
        };
        facts.hdmi_card = fs.exists(&folder).then(id);
    }
    // AUDIO-BT: read only while the key says a sink is connected (a few small files, at a change).
    if let Some(card) = cards.bt.as_ref().filter(|_| facts.bt_sink) {
        facts.bt_forwarder = fs
            .read_line(BT_AUDIO_PID_FILE)
            .and_then(|line| fs.read_line(text([b"/proc/", pid_from(&line)?, b"/comm"])))
            .is_some_and(|comm| comm == BT_AUDIO_COMM.as_bytes());
        facts.bt_card_found = fs
            .read_line(format!("/proc/asound/card{card}/id"))
            .is_some_and(|id| id == BT_CARD_ID.as_bytes());
    }
    facts
}

/// A pid file's pid: digits only, not 0.
fn pid_from(line: &[u8]) -> Option<&[u8]> {
    let end = line.iter().rposition(|c| *c > b' ')? + 1;
    let pid = &line[..end];
    let is_pid = end <= 10 && pid.iter().all(u8::is_ascii_digit) && pid.iter().any(|c| *c != b'0');
    is_pid.then_some(pid)
}

// ---- Following the card (AUDIO-ROUTE; DECISIONS.md CU-AUDIO-ROUTE) --------------------------------------------------

/// The card the session chose ("0" to "7"), written by the AudioCard module on every change. Nano's AudioAlsa and the
/// routing PCM (libthimsy-audioroute) read it.
pub const KEY_AUDIO_CARD: &str = "sys.thimsy.audio.card";
/// How a running program follows a change of card: "live" (unset: the default) or "launch".
pub const KEY_AUDIO_ROUTE_MODE: &str = "persist.thimsy.audio.route";
/// The environment variable /etc/alsa/conf.d/20-route.conf reads to pick "default"'s end: "live" (the routing PCM) or
/// "launch" (the card's dmix, chosen when the stream opens).
pub const ENV_AUDIO_ROUTE: &str = "THIMSY_AUDIO_ROUTE";
/// 20-route.conf gives cards 0 to 7 a dmix ipc_key each (thimsy.dmix_ipc_key.<N>).
pub const MAX_ROUTE_CARD: i64 = 7;
/// The routing PCM's alsa-lib plugin, which each alsa-lib looks for in its own plugin directory. The aarch64 one is
/// libthimsy-audioroute's install path. The armhf one is a guess until the 32-bit userland builds a copy (TODO.md,
/// AUDIO-ROUTE): an armhf game gets "launch" while it is missing.
pub const ROUTE_PLUGIN_64: &str = "/usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so";
pub const ROUTE_PLUGIN_32: &str = "/usr/lib32/alsa-lib/libasound_module_pcm_thimsy_route.so";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RouteMode {
    Live,
    Launch,
}

impl RouteMode {
    /// persist.thimsy.audio.route's value, trimmed as [`trim_like_java`]: "launch" is Launch, anything else (unset
    /// included) is Live.
    pub fn from_value(value: &[u8]) -> Self {
        match trim_like_java(value) {
            b"launch" => Self::Launch,
            _ => Self::Live,
        }
    }

    /// The value of THIMSY_AUDIO_ROUTE.
    pub fn name(self) -> &'static str {
        match self {
            Self::Live => "live",
            Self::Launch => "launch",
        }
    }

    /// The mode a program gets: this one, but Launch when the routing plugin for the program's ABI is not on the image
    /// (20-route.conf's live end would then fail to open).
    pub fn effective(self, plugin_present: bool) -> Self {
        if plugin_present { self } else { Self::Launch }
    }
}

/// The routing plugin's path for a game's ABI ("armhf" or anything else, which is aarch64).
pub fn route_plugin_for(abi: &[u8]) -> &'static str {
    match abi {
        b"armhf" => ROUTE_PLUGIN_32,
        _ => ROUTE_PLUGIN_64,
    }
}

/// A card 20-route.conf serves: one digit, "0" to "7".
pub fn routable_card(card: &str) -> bool {
    matches!(card.as_bytes(), [b'0'..=b'7'])
}

// ---- Bluetooth audio (AUDIO-BT; FEATURE-GAPS N-5; DECISIONS.md CU-AUDIO-BT) -----------------------------------------
//
// bluez-alsa (bluealsa, A2DP source) plays to the headphones, but takes one client per device, and Nano and a game each
// keep several streams open. So the Bluetooth output is a sound card of its own: snd-aloop, loaded by D35bluetooth as
// card DEFAULT_BT_CARD with id BT_CARD_ID. Its playback side is that card's dmix (20-route.conf's thimsy_card, as every
// card's), so every stream mixes there; thimsy-btaudio (libthimsy-audioroute) reads its capture side and writes it to
// bluealsa's PCM. thimsy-btaudio sets sys.thimsy.audio.a2dp to "1" while a sink is connected and it forwards.
//
// The rule: while the key says "1", thimsy-btaudio runs and the loopback card is there, the session chooses the
// loopback card, whatever Audio Output says and whether or not Nano is docked: Android's audio policy plays media on a
// connected Bluetooth sink before the speaker, the headphone jack and HDMI. So the routing PCM, Nano in "launch" mode,
// each game's ALSA_CARD and the EQ (not the speaker: CU-EQ) all follow it with no change of their own.

/// "1" while thimsy-btaudio forwards to a connected A2DP sink; unset otherwise.
pub const KEY_BT_AUDIO: &str = "sys.thimsy.audio.a2dp";
/// thimsy-btaudio's pidfile, which D35bluetooth writes, and its name in /proc/<pid>/comm.
pub const BT_AUDIO_PID_FILE: &str = "/run/thimsy-btaudio.pid";
pub const BT_AUDIO_COMM: &str = "thimsy-btaudio";
/// The loopback card: D35bluetooth's "modprobe snd-aloop index=7 id=ThimsyBt". Card 7 is the last 20-route.conf serves;
/// device.json's audio.bt_card_index moves it on a device that has a card 7.
pub const DEFAULT_BT_CARD: i64 = 7;
pub const BT_CARD_ID: &str = "ThimsyBt";

// ---- A volume per output (Multi-Volume, FEATURE-GAPS S-25e; DECISIONS.md CU-AUDIO-BT) -------------------------------
//
// The volume keys step one level, 0 to 100. With Multi-Volume off (persist.gammaos.audio.multivolume, Android's key,
// off by default) it is one level for every output, kept in persist.thimsy.audio.volume, as before. With it on, each
// output keeps its own, persist.thimsy.audio.volume.<output>, and a change of output brings that output's level back
// (one not set yet starts from the shared level). Turning the switch on or off changes nothing that is heard
// (volume_level_stays). Either way the level is set on the mixer of the output that plays now, at each step and at each
// change of output:
//   - speaker and headphones: the built-in card's control (ro.thimsy.audio.volume_control, Master);
//   - HDMI: also the built-in card's (W38-audio-3: an HDMI card has no volume control);
//   - Bluetooth: bluez-alsa's control of the sink connected last, "A2DP" on the control device
//     "bluealsa:DEV=00:00:00:00:00:00" (bluealsa's soft volume, or the headphones' own volume).

/// Android's Multi-Volume switch (Settings > Thimsy Toolbox; nano/NanoMenuSettingsTree.cpp).
pub const KEY_MULTI_VOLUME_SWITCH: &str = "persist.gammaos.audio.multivolume";
/// The one level, and the levels per output.
pub const KEY_SHARED_VOLUME: &str = "persist.thimsy.audio.volume";
pub const KEY_VOLUME_SPEAKER: &str = "persist.thimsy.audio.volume.speaker";
pub const KEY_VOLUME_HEADPHONES: &str = "persist.thimsy.audio.volume.headphones";
pub const KEY_VOLUME_HDMI: &str = "persist.thimsy.audio.volume.hdmi";
pub const KEY_VOLUME_A2DP: &str = "persist.thimsy.audio.volume.a2dp";
/// "1" while something is in the headphone jack (the Jack module publishes it while Multi-Volume is on:
/// modules/jack.rs).
pub const KEY_AUDIO_HEADPHONES: &str = "sys.thimsy.audio.headphones";
/// bluez-alsa's control device (the sink connected last) and its control (single-device mode names a control by its
/// profile). TODO(Phase 0, Bluetooth audio): read both from `amixer -D <device> scontrols` with headphones connected.
pub const BT_MIXER_DEVICE: &str = "bluealsa:DEV=00:00:00:00:00:00";
pub const BT_MIXER_CONTROL: &str = "A2DP";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum VolumeOutput {
    Speaker,
    Headphones,
    Hdmi,
    Bluetooth,
}

impl VolumeOutput {
    /// The key suffix and the log's name.
    pub fn name(self) -> &'static str {
        match self {
            Self::Speaker => "speaker",
            Self::Headphones => "headphones",
            Self::Hdmi => "hdmi",
            Self::Bluetooth => "a2dp",
        }
    }
}

/// The output that plays now: the card the session published (sys.thimsy.audio.card) and the jack. The Bluetooth card
/// is Bluetooth; the HDMI card (when it is not the built-in one) HDMI; else the headphones while `headphones` is "1",
/// the speaker otherwise.
pub fn volume_output_for(card: &[u8], cards: &AudioCards, headphones: &[u8]) -> VolumeOutput {
    let card = trim_like_java(card);
    let is = |other: &Option<String>| other.as_ref().is_some_and(|other| card == other.as_bytes());
    if is(&cards.bt) {
        VolumeOutput::Bluetooth
    } else if is(&cards.hdmi) && card != cards.builtin.as_bytes() {
        VolumeOutput::Hdmi
    } else if trim_like_java(headphones) == b"1" {
        VolumeOutput::Headphones
    } else {
        VolumeOutput::Speaker
    }
}

/// Android's property_get_bool: "1", "y", "yes", "on", "true" are true; "0", "n", "no", "off", "false" false; anything
/// else (unset included) `default`.
pub fn android_bool(value: &[u8], default: bool) -> bool {
    match value {
        b"1" | b"y" | b"yes" | b"on" | b"true" => true,
        b"0" | b"n" | b"no" | b"off" | b"false" => false,
        _ => default,
    }
}

/// The key a level is kept in: the shared one, or the output's own while Multi-Volume is on.
pub fn volume_key_for(out: VolumeOutput, multi_volume: bool) -> &'static str {
    match out {
        _ if !multi_volume => KEY_SHARED_VOLUME,
        VolumeOutput::Speaker => KEY_VOLUME_SPEAKER,
        VolumeOutput::Headphones => KEY_VOLUME_HEADPHONES,
        VolumeOutput::Hdmi => KEY_VOLUME_HDMI,
        VolumeOutput::Bluetooth => KEY_VOLUME_A2DP,
    }
}

/// Whether the level that plays stays, and is kept in the new key, when its key changes from `key_was` to `key_now`:
/// Multi-Volume was turned on or off (one of the two is the shared key) and the sound stays on the same mixer. The new
/// key may hold an older, much louder level, and only a volume key makes the sound louder. The speaker and the
/// headphones share a mixer, so it holds too when the jack is first read as the switch goes on (modules/jack.rs): the
/// plug was in before. Another output while the switch stays, or another mixer, brings the new key's own level.
pub fn volume_level_stays(key_was: &str, key_now: &str, other_mixer: bool) -> bool {
    !other_mixer && (key_was == KEY_SHARED_VOLUME) != (key_now == KEY_SHARED_VOLUME)
}

/// A level from the output's key, else the shared key, else `fallback`: 0 to 100, digits only.
pub fn volume_level_from(own: &[u8], shared: &[u8], fallback: i32) -> i32 {
    level_of(own)
        .or_else(|| level_of(shared))
        .unwrap_or(fallback.clamp(0, 100))
}

/// 0 to 100 from at most three digits.
fn level_of(value: &[u8]) -> Option<i32> {
    let level = i32::try_from(whole_number(trim_like_java(value), 3)?).ok()?;
    (level <= 100).then_some(level)
}

// The start of the device with Multi-Volume on. D20sound restores the mixer as it was at power-off, after the jack was
// read, and that may be another output's level: headphones put in while the device was off would play at the speaker's.
// So the session asks for the built-in card's volume to be left at its lowest (RESTORE_OWN, before Nano starts),
// D20sound says when it is there (RESTORE_LOWEST), and the session then sets the level of the output that plays and
// empties the key. With Multi-Volume off the key stays unset and D20sound restores the level as before.
pub const KEY_VOLUME_RESTORE: &str = "sys.thimsy.audio.restore";
pub const RESTORE_OWN: &str = "own";
pub const RESTORE_LOWEST: &str = "lowest";

/// Whether the session is to set the level now: D20sound has said so, or the deferred services are over and it never
/// did (it could not write the key). An empty key: set already, or Multi-Volume was off, and the level that plays is
/// not touched (a session started again in the same boot).
pub fn volume_due_after_restore(restore: &[u8], deferred_over: bool) -> bool {
    restore == RESTORE_LOWEST.as_bytes() || deferred_over && !restore.is_empty()
}

/// The mixer an output's level goes to: amixer's device and the control.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct VolumeMixer {
    /// A sound card; None for bluez-alsa's control device
    pub card: Option<String>,
    pub control: Vec<u8>,
}

pub fn volume_mixer_for(
    out: VolumeOutput,
    cards: &AudioCards,
    builtin_control: &[u8],
) -> VolumeMixer {
    if out == VolumeOutput::Bluetooth {
        return VolumeMixer {
            card: None,
            control: BT_MIXER_CONTROL.into(),
        };
    }
    // The speaker, the headphones and HDMI: the built-in card (W38-audio-3).
    VolumeMixer {
        card: Some(cards.builtin().into()),
        control: match builtin_control {
            b"" => b"Master".into(),
            control => control.into(),
        },
    }
}

/// `amixer -q -c <card> -M sset <control> playback <level>%`, or `-D <ctl device> sset <control> <level>%`.
pub fn amixer_argv(amixer: &[u8], mixer: &VolumeMixer, level: i32) -> Vec<Vec<u8>> {
    let level = format!("{}%", level.clamp(0, 100));
    let argv: &[&[u8]] = match &mixer.card {
        // A card's register steps are not loudness: without -M, 60 on the RK817 is about -38 dB, near silence
        // (CU-FIRST-BOOT-18). "playback": "Master" may be a capture control too.
        Some(card) => &[
            b"-c",
            card.as_bytes(),
            b"-M",
            b"sset",
            &mixer.control,
            b"playback",
        ],
        // bluez-alsa's control has its own loudness curve, so it stays raw.
        None => &[b"-D", BT_MIXER_DEVICE.as_bytes(), b"sset", &mixer.control],
    };
    let ends = [&[amixer, b"-q"], argv, &[level.as_bytes()]].concat();
    ends.into_iter().map(<[u8]>::to_vec).collect()
}
