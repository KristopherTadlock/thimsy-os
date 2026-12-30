// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The store keys thimsy-btagent shares with Nano and thimsy-session, and their value formats
//! (linux/docs/bluetooth.md, "The agent's keys"; DECISIONS.md CU-BT-AGENT).
//!
//! Nano's Bluetooth wizard already speaks Android's keys (NanoMenuPS3Menu.cpp, NanoMenuSettings.cpp); on Linux the agent
//! is their other end, in place of gammaos-net and the BondStateMachine patch ([`keys`]).
//!
//! The variants are Android's BluetoothDevice.PAIRING_VARIANT_* numbers, which the wizard reads. Every value fits
//! Android's 91-byte limit: a device name is cut.

use thimsy_base::config::MAX_VALUE_LENGTH;

pub mod keys {
    /// agent -> Nano, `<seq>\t<variant>\t<key>`: a question about the pairing Nano started ("" once answered or gone)
    pub const PAIR_REQUEST: &str = "sys.gammaos.bt.pair_request";
    /// Nano -> agent, `<seq> pin <text>`, `<seq> confirm`, `<seq> cancel`, or a plain `cancel` (Back while registering)
    pub const PAIR_REPLY: &str = "sys.gammaos.bt.pair_reply";
    /// Nano -> agent, `1` while Receive Registration Request waits
    pub const INBOUND_OPEN: &str = "sys.gammaos.bt.inbound_open";
    /// agent -> Nano, `<mac>\t<name>\t<variant>\t<key>`: a device asks to register; Nano clears it when it has read it
    pub const INBOUND: &str = "sys.gammaos.bt.inbound";
    /// agent -> Nano, a code to type on the other device
    pub const PASSKEY: &str = "sys.gammaos.bt.passkey";
    /// agent -> Nano, with the code: 4, or 5 for a legacy PIN
    pub const PK_VARIANT: &str = "sys.gammaos.bt.pk_variant";

    // Thimsy's own, for what Android did inside gammaos-net.

    /// agent, `1` while it is BlueZ's default agent
    pub const READY: &str = "sys.thimsy.btagent.ready";
    /// Nano -> agent, `<seq>\t<mac>\t<mode>[\t<pin>]`: pair this device; mode ask (the user answers), pin (answer with
    /// `<pin>`) or auto (as gammaos-net's pair without --ask)
    pub const PAIR_CMD: &str = "sys.thimsy.bt.pair_cmd";
    /// agent -> Nano, `<seq> pairing` at once (the agent took the command), then `<seq> ok` or `<seq> error:<why>`
    pub const PAIR_RESULT: &str = "sys.thimsy.bt.pair_result";
    /// Nano -> agent, `<mac> accept` or `<mac> reject`; the agent clears it
    pub const INBOUND_REPLY: &str = "sys.thimsy.bt.inbound_reply";
    /// session -> agent, `<seq>`: the device woke; power the controller on and connect the trusted input devices
    pub const RESUME: &str = "sys.thimsy.bt.resume";
    /// session, `sleeping` stops a reconnect under way
    pub const POWER_STATE: &str = "sys.thimsy.power.state";
}

/// Android's pairing variants (BluetoothDevice.PAIRING_VARIANT_*).
pub mod variant {
    /// type a PIN (RequestPinCode)
    pub const PIN: u32 = 0;
    /// type the pass key the device shows (RequestPasskey)
    pub const PASSKEY: u32 = 1;
    /// do the two codes match (RequestConfirmation)
    pub const CONFIRM: u32 = 2;
    /// just accept (RequestAuthorization)
    pub const CONSENT: u32 = 3;
    /// type this code on the device (DisplayPasskey)
    pub const DISPLAY_PASSKEY: u32 = 4;
    /// type this PIN on the device (DisplayPinCode)
    pub const DISPLAY_PIN: u32 = 5;
}

/// "AA:BB:CC:DD:EE:FF": six pairs of hex digits, given back in upper case.
pub fn mac(text: &[u8]) -> Option<String> {
    let good = |(i, c): (usize, &u8)| match i % 3 {
        2 => *c == b':',
        _ => c.is_ascii_hexdigit(),
    };
    let valid = text.len() == 17 && text.iter().enumerate().all(good);
    valid.then(|| String::from_utf8_lossy(text).to_ascii_uppercase())
}

/// The address in a BlueZ device path ("/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF"); "" when the path is not a device's.
pub fn mac_of_path(path: &str) -> String {
    let address = path.rsplit_once("/dev_").map(|(_, a)| a.replace('_', ":"));
    address.and_then(|a| mac(a.as_bytes())).unwrap_or_default()
}

/// A pass key as the wizard shows it: six digits, zero-padded.
pub fn passkey_text(passkey: u32) -> String {
    format!("{passkey:06}")
}

fn digits(text: &[u8], most: usize) -> Option<u64> {
    if text.is_empty() || text.len() > most || !text.iter().all(u8::is_ascii_digit) {
        return None;
    }
    Some(text.iter().fold(0, |v, c| v * 10 + u64::from(c - b'0')))
}

fn sequence(text: &[u8]) -> Option<u64> {
    digits(text, 18).filter(|n| *n != 0)
}

fn split_once(text: &[u8], at: u8) -> Option<(&[u8], &[u8])> {
    let i = text.iter().position(|c| *c == at)?;
    Some((&text[..i], &text[i + 1..]))
}

/// A value's leading sequence number and the rest: "12 confirm" -> 12, "confirm".
pub fn split_seq(value: &[u8]) -> Option<(u64, &[u8])> {
    let (seq, rest) = split_once(value, b' ')?;
    Some((sequence(seq)?, rest))
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Mode {
    /// the user answers
    Ask,
    /// answer with this PIN
    Pin(String),
    Auto,
}

impl Mode {
    pub fn name(&self) -> &'static str {
        match self {
            Self::Ask => "ask",
            Self::Pin(_) => "pin",
            Self::Auto => "auto",
        }
    }
}

/// [`keys::PAIR_CMD`]
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PairCmd {
    pub seq: u64,
    pub mac: String,
    pub mode: Mode,
}

pub fn parse_pair_cmd(value: &[u8]) -> Option<PairCmd> {
    let mut fields = value.split(|c| *c == b'\t');
    let seq = sequence(fields.next()?)?;
    let mac = mac(fields.next()?)?;
    let mode = fields.next()?;
    let pin = fields.next();
    if fields.next().is_some() {
        return None;
    }
    let mode = match (mode, pin) {
        (b"pin", Some(pin)) => Mode::Pin(valid_pin(pin)?),
        (b"ask", None | Some(b"")) => Mode::Ask,
        (b"auto", None | Some(b"")) => Mode::Auto,
        _ => return None,
    };
    Some(PairCmd { seq, mac, mode })
}

/// [`keys::PAIR_REPLY`]
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum PairReply {
    /// "cancel" alone
    Back,
    /// to the question of this number
    To(u64, Answer),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Answer {
    Pin(Vec<u8>),
    Confirm,
    Cancel,
}

pub fn parse_pair_reply(value: &[u8]) -> Option<PairReply> {
    if value == b"cancel" {
        return Some(PairReply::Back);
    }
    let (seq, rest) = split_seq(value)?;
    let answer = match rest {
        b"confirm" => Answer::Confirm,
        b"cancel" => Answer::Cancel,
        _ => {
            // The wizard writes what was typed; surrounding blanks are not part of a PIN.
            let mut pin = rest.strip_prefix(b"pin ")?;
            while let [b' ', inner @ ..] | [inner @ .., b' '] = pin {
                pin = inner;
            }
            Answer::Pin(pin.to_vec())
        }
    };
    Some(PairReply::To(seq, answer))
}

/// [`keys::PAIR_REQUEST`]
pub fn format_pair_request(seq: u64, variant: u32, key: &str) -> String {
    format!("{seq}\t{variant}\t{key}")
}

/// [`keys::INBOUND`]: the name has its tabs and line breaks made spaces, and is cut (at a character's start) so that the
/// value fits.
pub fn format_inbound(mac: &str, name: &str, variant: u32, key: &str) -> String {
    let name = name.replace(['\t', '\n', '\r'], " ");
    let tail = format!("\t{variant}\t{key}");
    let mut room = MAX_VALUE_LENGTH.saturating_sub(mac.len() + 1 + tail.len());
    if name.len() <= room {
        room = name.len();
    }
    while !name.is_char_boundary(room) {
        room -= 1;
    }
    format!("{mac}\t{}{tail}", &name[..room])
}

/// [`keys::INBOUND_REPLY`]: the address, and whether the device is accepted.
pub fn parse_inbound_reply(value: &[u8]) -> Option<(String, bool)> {
    let (address, verb) = split_once(value, b' ')?;
    let accept = match verb {
        b"accept" => true,
        b"reject" => false,
        _ => return None,
    };
    Some((mac(address)?, accept))
}

/// A PIN Nano may give (BlueZ's RequestPinCode answer): 1 to 16 printable ASCII characters, no space.
pub fn valid_pin(pin: &[u8]) -> Option<String> {
    let valid = (1..=16).contains(&pin.len()) && pin.iter().all(u8::is_ascii_graphic);
    valid.then(|| String::from_utf8_lossy(pin).into_owned())
}

/// A pass key typed in (RequestPasskey's answer): 1 to 6 digits.
pub fn parse_passkey(text: &[u8]) -> Option<u32> {
    digits(text, 6).and_then(|n| u32::try_from(n).ok())
}

/// "org.bluez.Error.AuthenticationFailed" -> "AuthenticationFailed": the last part of a D-Bus error name, for
/// [`keys::PAIR_RESULT`].
pub fn short_error(name: &str) -> &str {
    match name.rsplit('.').next() {
        None | Some("") => "Failed",
        Some(last) => last,
    }
}
