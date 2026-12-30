// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The pairing agent's decisions (linux/docs/bluetooth.md; DECISIONS.md CU-BT-AGENT). BlueZ is the [`Bus`] (bus.rs on the
//! device, a fake in the tests), the store, the clock and the log the [`World`].
//!
//! BlueZ asks the default agent (org.bluez.Agent1) about every pairing that needs an answer. The agent tells them apart:
//!   - Nano's own pairing: the device the agent was asked to pair (sys.thimsy.bt.pair_cmd), which the agent pairs itself
//!     (Device1.Pair on its own connection, so BlueZ asks this agent, not another one). In mode "ask" each question goes
//!     to the wizard (sys.gammaos.bt.pair_request, answered through pair_reply), as gammaos-net bt pair --ask does on
//!     Android; in mode "pin" the PIN answers PIN and pass-key questions; in mode "auto" the agent answers what it can
//!     (PIN 0000, codes confirmed) as gammaos-net's pair without --ask does.
//!   - Another device asking to pair (inbound): only while Receive Registration Request is open
//!     (sys.gammaos.bt.inbound_open=1). The request goes to the wizard (sys.gammaos.bt.inbound) and waits for its accept
//!     or reject (sys.thimsy.bt.inbound_reply); otherwise it is refused at once, as nothing on screen could answer it.
//!     The wizard's Yes leaves the receive screen (inbound_open=0) just before it sends the accept, so a request still
//!     waiting when the screen closes gets [`LEAVE_GRACE`] more for its answer, then is refused.
//!   - A profile of a device (AuthorizeService): allowed for a paired device, the one being paired and one the user
//!     accepted, until BlueZ says it is paired, Receive is opened again or [`ASK_TIMEOUT`] has passed since the Yes or the
//!     last key typed on it; refused otherwise.
//!
//! A question nobody answers within [`ASK_TIMEOUT`] is refused, as Android's prompt gives up after a minute. One question
//! at a time: a second device asking meanwhile is refused ("busy"). After Back, every later question of Nano's pairing is
//! refused, in each mode.
//!
//! After a wake, thimsy-session's BtSleep module writes sys.thimsy.bt.resume: the agent powers the controllers on and
//! connects the paired, trusted input devices that are not connected, one at a time, at most [`MOST_RECONNECTS`], then
//! the headphones or speaker that were connected when the device went to sleep; each bounded by [`CONNECT_TIMEOUT`] and
//! all by [`RESUME_MOST`], of which the headphones' own try is kept for them. A pad that is not reached in that time still
//! comes back when it is switched on: BlueZ lets a paired pad connect. A Bluetooth controller of the device's own that is
//! not back yet (one that starts again after a suspend is gone for a moment) is asked again every [`POWER_RETRY`],
//! [`POWER_TRIES`] times in all. An answer that was still due when a wake ended is not taken for the next wake's.

use std::collections::{BTreeMap, VecDeque};
use std::rc::Rc;

use thimsy_base::show;

use super::protocol::{
    Answer, Mode, PairReply, format_inbound, format_pair_request, keys, mac_of_path,
    parse_inbound_reply, parse_pair_cmd, parse_pair_reply, parse_passkey, passkey_text,
    short_error, split_seq, valid_pin, variant,
};
use super::{Ms, World};

/// A question waits this long for its answer.
pub const ASK_TIMEOUT: Ms = 60_000;
/// An answer after the wizard left Receive.
pub const LEAVE_GRACE: Ms = 3000;
/// Device1.Pair in mode ask (Nano waits 320 s).
pub const PAIR_ASK_TIMEOUT: Ms = 310_000;
/// Device1.Pair otherwise (Nano waits 60 s).
pub const PAIR_TIMEOUT: Ms = 55_000;
/// Input devices tried after a wake: one per player.
const MOST_RECONNECTS: usize = 16;
/// Each of them.
pub const CONNECT_TIMEOUT: Ms = 8000;
const POWER_TIMEOUT: Ms = 5000;
/// After a wake, while no controller powers on.
pub const POWER_TRIES: u32 = 5;
pub const POWER_RETRY: Ms = 2000;
/// The whole reconnect.
pub const RESUME_MOST: Ms = 40_000;
/// gammaos-net's and Android's default PIN.
const AUTO_PIN: &str = "0000";
/// pair_result's reason when the agent ends before the pairing does.
const STOPPED: &str = "Stopped";
const ALREADY_PAIRED: &str = "org.bluez.Error.AlreadyExists";

/// The keys the agent watches, in the order a change is handled.
pub const WATCHED: [&str; 6] = [
    keys::PAIR_CMD,
    keys::PAIR_REPLY,
    keys::INBOUND_OPEN,
    keys::INBOUND_REPLY,
    keys::RESUME,
    keys::POWER_STATE,
];

/// What the agent knows of a device (org.bluez.Device1's properties).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Device {
    /// its object path, under the controller that knows it
    pub path: String,
    /// "" when BlueZ does not have the object
    pub mac: String,
    /// Alias (BlueZ's Name, else the address with dashes)
    pub name: String,
    pub paired: bool,
    pub trusted: bool,
    pub connected: bool,
    /// a HID device: Class's major class 0x05, or an Icon of "input-*"
    pub input: bool,
    /// headphones or a speaker: major class 0x04, or an Icon of "audio-*"
    pub audio: bool,
}

/// The path of the device with that address among BlueZ's devices, for a pairing. With two controllers (a USB stick
/// beside the built-in one) both may know the device: the one it is not paired with yet is where the user found it
/// (bluetoothctl's scan runs on one of them, and not always on the first), so that one is taken first.
pub fn device_to_pair<'a>(devices: &'a [Device], mac: &str) -> Option<&'a str> {
    let known = || devices.iter().filter(|d| d.mac.eq_ignore_ascii_case(mac));
    let found = known().find(|d| !d.paired).or_else(|| known().next());
    found.map(|d| &*d.path)
}

/// How long to wait before a registration with BlueZ that failed is tried again, given the wait before that try (0: the
/// first failure): twice as long each time, within limits.
pub fn next_retry(last: Ms) -> Ms {
    match last {
        ..=0 => 2000,
        _ => (last * 2).min(30_000),
    }
}

/// An agent request of BlueZ's that waits for its answer.
pub type Call = u64;

/// BlueZ, as the agent uses it. What BlueZ answers later comes back through [`Agent::pair_done`],
/// [`Agent::powered_done`] and [`Agent::connect_done`]; the other calls are short (under a second).
pub trait Bus {
    fn reply_pin(&self, call: Call, pin: &str);
    fn reply_passkey(&self, call: Call, passkey: u32);
    fn reply_ok(&self, call: Call);
    /// org.bluez.Error.Rejected, or org.bluez.Error.Canceled when `canceled`.
    fn reject(&self, call: Call, why: &str, canceled: bool);

    fn device(&self, path: &str) -> Device;
    /// Every device BlueZ knows, on every controller. None: BlueZ did not answer.
    fn devices(&self) -> Option<Vec<Device>>;

    /// Device1.Pair. The answer always comes, also when the call could not be sent, and never from inside this call; so
    /// do those of `connect` and `power_on`.
    fn pair(&self, path: &str, timeout: Ms);
    fn cancel_pairing(&self, path: &str);
    fn set_trusted(&self, path: &str);
    fn connect(&self, path: &str, timeout: Ms);
    /// Every controller; the answer is a yes when one took it.
    fn power_on(&self, timeout: Ms);
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Kind {
    PinCode,
    Passkey,
    Confirm,
    Consent,
    /// a code to show, with nothing to answer
    Display,
}

enum From {
    /// the device being paired: the pair_request's number
    Ours(u64),
    /// another one: the value written to sys.gammaos.bt.inbound
    Another(Vec<u8>),
}

/// The question on screen.
struct Pending {
    /// None: nothing to answer (a display)
    call: Option<Call>,
    kind: Kind,
    from: From,
    path: String,
    mac: String,
    key: String,
    deadline: Ms,
}

struct Pairing {
    seq: u64,
    mac: String,
    path: String,
    mode: Mode,
    declined: bool,
}

/// The device the user accepted last, while its pairing goes on.
struct Accepted {
    path: String,
    /// the code shown for it, if any
    key: String,
    until: Ms,
}

/// A wake's reconnect.
struct Resume {
    deadline: Ms,
    /// an answer to power_on is due
    powering: bool,
    /// tries of power_on that failed
    failed: u32,
    /// the next try
    again_at: Option<Ms>,
    /// the devices still to connect
    queue: VecDeque<String>,
    /// the queue ends with the headphones or speaker
    sound_waits: bool,
    connecting: Option<String>,
}

pub struct Agent {
    bus: Rc<dyn Bus>,
    world: Rc<dyn World>,
    /// the watched keys' values the agent last saw
    seen: BTreeMap<&'static str, Vec<u8>>,
    pending: Option<Pending>,
    pairing: Option<Pairing>,
    asked: u64,
    accepted: Option<Accepted>,
    registered: bool,
    resume: Option<Resume>,
    /// address of the headphones or speaker connected at the last sleep
    sound_at_sleep: String,
    /// answers still due from wakes that ended
    stale_powers: u32,
    /// the same, by path
    stale_connects: BTreeMap<String, u32>,
}

impl Agent {
    pub fn new(bus: Rc<dyn Bus>, world: Rc<dyn World>) -> Self {
        Self {
            bus,
            world,
            seen: BTreeMap::new(),
            pending: None,
            pairing: None,
            asked: 0,
            accepted: None,
            registered: false,
            resume: None,
            sound_at_sleep: String::new(),
            stale_powers: 0,
            stale_connects: BTreeMap::new(),
        }
    }

    #[cfg(test)]
    pub fn is_pairing(&self) -> bool {
        self.pairing.is_some()
    }

    #[cfg(test)]
    pub fn is_asking(&self) -> bool {
        self.pending.is_some()
    }

    fn log(&self, line: &str) {
        self.world.log(line);
    }

    fn get(&self, key: &str) -> Vec<u8> {
        self.world.get(key)
    }

    fn set(&mut self, key: &'static str, value: &str) {
        self.world.set(key, value.as_bytes());
        self.seen.insert(key, value.into());
    }

    /// Empties a key that has a value.
    fn clear(&mut self, key: &'static str) {
        if !self.get(key).is_empty() {
            self.set(key, "");
        }
    }

    /// Reads the keys as they are now without acting on them (a pair_cmd left from before the agent started is not a
    /// request), clears a question or a code a previous agent left on screen, and fails the pairing it was killed in.
    pub fn start(&mut self) {
        for key in WATCHED {
            self.seen.insert(key, self.get(key));
        }
        self.clear(keys::PAIR_REQUEST);
        self.clear(keys::PAIR_REPLY);
        self.clear(keys::INBOUND);
        self.clear(keys::INBOUND_REPLY);
        self.clear_passkey();
        if let Some((seq, b"pairing")) = split_seq(&self.get(keys::PAIR_RESULT)) {
            self.set(keys::PAIR_RESULT, &format!("{seq} error:{STOPPED}"));
        }
        // Not the default agent until BlueZ says so (a previous agent may have died with it set).
        self.clear(keys::READY);
    }

    /// BlueZ took (true) or dropped (false) this agent as its default.
    pub fn set_registered(&mut self, registered: bool) {
        if registered == self.registered {
            return;
        }
        self.registered = registered;
        self.set(keys::READY, if registered { "1" } else { "" });
        self.log(if registered {
            "the default agent"
        } else {
            "no longer the default agent"
        });
    }

    /// Nano's own pairing, when `path` is its device.
    fn ours(&mut self, path: &str) -> Option<&mut Pairing> {
        self.pairing.as_mut().filter(|p| p.path == path)
    }

    fn accepted(&mut self, path: &str) -> Option<&mut Accepted> {
        self.accepted.as_mut().filter(|a| a.path == path)
    }

    fn publish_passkey(&mut self, variant: u32, key: &str) {
        self.set(keys::PASSKEY, key);
        self.set(keys::PK_VARIANT, &variant.to_string());
    }

    fn clear_passkey(&mut self) {
        self.clear(keys::PASSKEY);
        self.clear(keys::PK_VARIANT);
    }

    /// The pass key on screen, if it is still that one.
    fn clear_code(&mut self, key: &str) {
        if !key.is_empty() && self.get(keys::PASSKEY) == key.as_bytes() {
            self.clear_passkey();
        }
    }

    fn drop_accepted(&mut self) {
        if let Some(accepted) = self.accepted.take() {
            self.clear_code(&accepted.key);
        }
    }

    fn clear_pending(&mut self) {
        let Some(pending) = self.pending.take() else {
            return;
        };
        match pending.from {
            From::Ours(_) => self.set(keys::PAIR_REQUEST, ""),
            From::Another(published) => {
                // Nano clears sys.gammaos.bt.inbound once it has read it; a request it never read goes.
                if self.get(keys::INBOUND) == published {
                    self.set(keys::INBOUND, "");
                }
                self.clear_code(&pending.key);
            }
        }
    }

    fn refuse_pending(&mut self, why: &str, canceled: bool) {
        let Some(pending) = &self.pending else {
            return;
        };
        match pending.call {
            Some(call) => self.bus.reject(call, why, canceled),
            None => self.bus.cancel_pairing(&pending.path), // a display: no call to refuse, so end the pairing
        }
        self.log(&format!("refused {}: {why}", pending.mac));
        self.clear_pending();
    }

    /// The question of Nano's own pairing on screen.
    fn asks_about_ours(&self) -> bool {
        matches!(&self.pending, Some(p) if matches!(p.from, From::Ours(_)))
    }

    /// Whether Back was pressed before this question of Nano's own pairing came: it is refused, in every mode.
    fn refused_by_back(&mut self, call: Call) -> bool {
        let declined = self.pairing.as_ref().is_some_and(|p| p.declined);
        if !declined && self.get(keys::PAIR_REPLY) != b"cancel" {
            return false;
        }
        self.bus.reject(call, "the user cancelled", true);
        self.set(keys::PAIR_REPLY, "");
        self.decline();
        true
    }

    fn decline(&mut self) {
        if let Some(pairing) = &mut self.pairing {
            pairing.declined = true;
        }
    }

    /// A question about Nano's own pairing, for the wizard.
    fn ask(&mut self, call: Call, path: &str, kind: Kind, variant: u32, key: &str) {
        let mac = mac_of_path(path);
        if self.pending.is_some() && !self.asks_about_ours() {
            // The wizard was closed on this pairing and opened again on Receive, which shows the other device.
            self.bus.reject(call, "busy with another request", false);
            self.log(&format!("refused {mac}: busy with another request"));
            return;
        }
        self.refuse_pending("another question came", false);
        self.asked += 1;
        self.set(
            keys::PAIR_REQUEST,
            &format_pair_request(self.asked, variant, key),
        );
        self.log(&format!("asked about {mac} (variant {variant})"));
        self.pending = Some(Pending {
            call: Some(call),
            kind,
            from: From::Ours(self.asked),
            path: path.into(),
            mac,
            key: key.into(),
            deadline: self.world.now() + ASK_TIMEOUT,
        });
    }

    /// Another device asks to pair; no call: it has a code to show.
    fn inbound(&mut self, call: Option<Call>, path: &str, kind: Kind, variant: u32, key: &str) {
        let mac = mac_of_path(path);
        let receiving = self.get(keys::INBOUND_OPEN) == b"1";
        let refused = match &mut self.pending {
            Some(p)
                if kind == Kind::Display
                    && p.path == path
                    && matches!(p.from, From::Another(_)) =>
            {
                p.key = key.into();
                return self.publish_passkey(variant, key); // the same request's code, now shown
            }
            Some(_) => Some("busy with another request"),
            None if !receiving => Some("not receiving registration requests"),
            None => None,
        };
        if let Some(why) = refused {
            match call {
                Some(call) => self.bus.reject(call, why, false),
                None => self.bus.cancel_pairing(path),
            }
            return self.log(&format!("refused {mac}: {why}"));
        }
        let mut name = self.bus.device(path).name;
        if name.is_empty() {
            name.clone_from(&mac);
        }
        let published = format_inbound(&mac, &name, variant, key);
        let deadline = self.world.now() + ASK_TIMEOUT;
        if kind == Kind::Display {
            self.publish_passkey(variant, key);
        }
        self.set(keys::INBOUND, &published);
        self.log(&format!(
            "registration request from {mac} (variant {variant})"
        ));
        self.pending = Some(Pending {
            call,
            kind,
            from: From::Another(published.into_bytes()),
            path: path.into(),
            mac,
            key: key.into(),
            deadline,
        });
    }

    // ---- org.bluez.Agent1, for the device at `path` ----

    pub fn request_pin_code(&mut self, call: Call, path: &str) {
        let Some(pairing) = self.ours(path) else {
            return self.inbound(Some(call), path, Kind::PinCode, variant::PIN, "");
        };
        let mode = pairing.mode.clone();
        if self.refused_by_back(call) {
            return;
        }
        match mode {
            Mode::Ask => self.ask(call, path, Kind::PinCode, variant::PIN, ""),
            Mode::Pin(pin) => self.bus.reply_pin(call, &pin),
            Mode::Auto => self.bus.reply_pin(call, AUTO_PIN),
        }
    }

    pub fn request_passkey(&mut self, call: Call, path: &str) {
        let Some(pairing) = self.ours(path) else {
            return self.inbound(Some(call), path, Kind::Passkey, variant::PASSKEY, "");
        };
        let (mode, mac) = (pairing.mode.clone(), pairing.mac.clone());
        if self.refused_by_back(call) {
            return;
        }
        let passkey = match mode {
            Mode::Ask => return self.ask(call, path, Kind::Passkey, variant::PASSKEY, ""),
            Mode::Pin(pin) => parse_passkey(pin.as_bytes()),
            Mode::Auto => None,
        };
        if let Some(passkey) = passkey {
            self.bus.reply_passkey(call, passkey);
        } else {
            self.bus.reject(call, "no pass key to give", false);
            self.log(&format!(
                "refused {mac}: the device wants a pass key and none was given"
            ));
        }
    }

    pub fn request_confirmation(&mut self, call: Call, path: &str, passkey: u32) {
        let key = passkey_text(passkey);
        let Some(pairing) = self.ours(path) else {
            return self.inbound(Some(call), path, Kind::Confirm, variant::CONFIRM, &key);
        };
        let asks = pairing.mode == Mode::Ask;
        if self.refused_by_back(call) {
            return;
        }
        if asks {
            self.ask(call, path, Kind::Confirm, variant::CONFIRM, &key);
        } else {
            self.bus.reply_ok(call); // gammaos-net's pair without --ask confirms
        }
    }

    pub fn request_authorization(&mut self, call: Call, path: &str) {
        if self.ours(path).is_none() {
            self.inbound(Some(call), path, Kind::Consent, variant::CONSENT, "");
        } else if !self.refused_by_back(call) {
            self.bus.reply_ok(call);
        }
    }

    pub fn authorize_service(&mut self, call: Call, path: &str, uuid: &str) {
        let mut allow = self.ours(path).is_some_and(|p| !p.declined);
        if !allow && self.bus.device(path).paired {
            allow = true;
            if self.accepted(path).is_some() {
                self.drop_accepted(); // its pairing is through: from now on Paired decides
            }
        }
        if allow || self.accepted(path).is_some() {
            self.bus.reply_ok(call);
        } else {
            self.bus.reject(call, "not a registered device", false);
            self.log(&format!(
                "refused service {uuid} of {}: not a registered device",
                mac_of_path(path)
            ));
        }
    }

    pub fn display_passkey(&mut self, path: &str, passkey: u32) {
        let key = passkey_text(passkey);
        let now = self.world.now();
        if let Some(pairing) = self.ours(path) {
            if !pairing.declined {
                self.publish_passkey(variant::DISPLAY_PASSKEY, &key);
            }
        } else if let Some(accepted) = self.accepted(path) {
            // BlueZ shows the code again for each key typed on the device: the registration goes on.
            accepted.key.clone_from(&key);
            accepted.until = now + ASK_TIMEOUT;
            self.publish_passkey(variant::DISPLAY_PASSKEY, &key);
        } else {
            self.inbound(None, path, Kind::Display, variant::DISPLAY_PASSKEY, &key);
        }
    }

    /// False: the pairing is to be refused.
    pub fn display_pin_code(&mut self, path: &str, pin: &str) -> bool {
        if let Some(pairing) = self.ours(path) {
            if pairing.declined {
                return false;
            }
            self.publish_passkey(variant::DISPLAY_PIN, pin);
            return true;
        }
        let why = if self.pending.is_some() {
            "busy with another request"
        } else if self.get(keys::INBOUND_OPEN) != b"1" {
            "not receiving registration requests"
        } else {
            self.inbound(None, path, Kind::Display, variant::DISPLAY_PIN, pin);
            return true;
        };
        self.log(&format!("refused {}: {why}", mac_of_path(path)));
        false
    }

    /// BlueZ withdrew its request (the device gave up, or BlueZ's own timeout): no reply is due.
    pub fn cancel(&mut self) {
        if let Some(pending) = &self.pending {
            self.log(&format!("BlueZ withdrew the request of {}", pending.mac));
            // The wizard sees its key go and goes back to waiting.
            self.clear_pending();
        }
    }

    /// BlueZ unregistered the agent (Agent1.Release, or bluetoothd went away).
    pub fn released(&mut self) {
        self.clear_pending();
        self.drop_accepted();
        self.set_registered(false);
    }

    /// The program ends (Bluetooth switched off, or the bus is gone): the answer to a pairing under way will not come, so
    /// it fails now. Nano would wait its 320 s for it and start no other meanwhile.
    pub fn stop(&mut self) {
        self.pairing_ends(Err(STOPPED));
        self.released();
    }

    // ---- the store ----

    /// A watched key changed (any of them: each is compared with what the agent last saw).
    pub fn keys_changed(&mut self) {
        for key in WATCHED {
            let value = self.get(key);
            if self.seen.get(key) == Some(&value) {
                continue;
            }
            self.seen.insert(key, value.clone());
            match key {
                keys::INBOUND_OPEN => self.on_inbound_open(&value),
                keys::POWER_STATE => self.on_power_state(&value),
                _ if value.is_empty() => {}
                keys::PAIR_CMD => self.on_pair_cmd(&value),
                keys::PAIR_REPLY => self.on_pair_reply(&value),
                keys::INBOUND_REPLY => self.on_inbound_reply(&value),
                _ => self.on_resume(),
            }
        }
    }

    fn on_pair_cmd(&mut self, value: &[u8]) {
        let Some(cmd) = parse_pair_cmd(value) else {
            return self.log("ignored a malformed pair command");
        };
        let mac = cmd.mac;
        let result = |r: &str| format!("{} {r}", cmd.seq);
        if self.pairing.is_some() {
            return self.set(keys::PAIR_RESULT, &result("error:busy"));
        }
        let Some(devices) = self.bus.devices() else {
            self.set(keys::PAIR_RESULT, &result("error:no answer"));
            return self.log(&format!("pair {mac}: BlueZ does not answer"));
        };
        let Some(path) = device_to_pair(&devices, &mac) else {
            self.set(keys::PAIR_RESULT, &result("error:unknown device"));
            return self.log(&format!("pair {mac}: BlueZ does not know the device"));
        };
        let timeout = match cmd.mode {
            Mode::Ask => PAIR_ASK_TIMEOUT,
            _ => PAIR_TIMEOUT,
        };
        self.clear_passkey();
        if self
            .seen
            .get(keys::PAIR_REPLY)
            .is_some_and(|v| v == b"cancel")
        {
            self.set(keys::PAIR_REPLY, ""); // an old Back
        }
        self.log(&format!("pairing {mac} ({})", cmd.mode.name()));
        // Nano knows the agent took it (else the registration fails).
        self.set(keys::PAIR_RESULT, &result("pairing"));
        self.bus.pair(path, timeout);
        self.pairing = Some(Pairing {
            seq: cmd.seq,
            mac,
            path: path.into(),
            mode: cmd.mode,
            declined: false,
        });
    }

    fn on_pair_reply(&mut self, value: &[u8]) {
        let (seq, answer) = match parse_pair_reply(value) {
            None => return self.set(keys::PAIR_REPLY, ""),
            Some(PairReply::Back) => return self.on_back(),
            Some(PairReply::To(seq, answer)) => (seq, answer),
        };
        let Some(pending) = &self.pending else {
            return self.set(keys::PAIR_REPLY, ""); // an answer to a question that has gone
        };
        if !matches!(pending.from, From::Ours(asked) if asked == seq) {
            return self.set(keys::PAIR_REPLY, "");
        }
        let (call, kind, mac) = (
            pending.call.unwrap_or_default(),
            pending.kind,
            pending.mac.clone(),
        );
        let verb = match &answer {
            Answer::Pin(_) => "pin",
            Answer::Confirm => "confirm",
            Answer::Cancel => "cancel",
        };
        let refused = match (&answer, kind) {
            (Answer::Cancel, _) => Some("the user declined"),
            (Answer::Confirm, Kind::Confirm | Kind::Consent) => {
                self.bus.reply_ok(call);
                None
            }
            (Answer::Pin(pin), Kind::PinCode) if let Some(pin) = valid_pin(pin) => {
                self.bus.reply_pin(call, &pin);
                None
            }
            (Answer::Pin(pin), Kind::Passkey) if let Some(passkey) = parse_passkey(pin) => {
                self.bus.reply_passkey(call, passkey);
                None
            }
            _ => Some("an answer that does not fit the question"),
        };
        if let Some(why) = refused {
            self.decline();
            self.bus.reject(call, why, false);
        }
        self.log(&format!("answered {mac}: {verb}"));
        self.clear_pending();
        self.set(keys::PAIR_REPLY, "");
    }

    fn on_back(&mut self) {
        if self.pairing.is_none() && !self.asks_about_ours() {
            return; // refused_by_back reads it later
        }
        if let Some(pairing) = &mut self.pairing {
            pairing.declined = true;
            self.bus.cancel_pairing(&pairing.path);
        }
        if self.asks_about_ours() {
            self.refuse_pending("the user cancelled", true);
        }
        self.set(keys::PAIR_REPLY, "");
        self.log("pairing cancelled");
    }

    fn on_inbound_open(&mut self, value: &[u8]) {
        if value == b"1" {
            // Receive again: the last registration is over, and that device is asked about anew.
            return self.drop_accepted();
        }
        // The wizard left Receive. Its Yes leaves it too, just before the accept (btWizStopReceive, then btConfirmInbound
        // on a worker thread), so a request still waiting is refused only if no answer comes in time (tick).
        let by = self.world.now() + LEAVE_GRACE;
        if let Some(pending) = &mut self.pending
            && matches!(pending.from, From::Another(_))
        {
            pending.deadline = pending.deadline.min(by);
        }
    }

    fn on_inbound_reply(&mut self, value: &[u8]) {
        self.set(keys::INBOUND_REPLY, "");
        let asked = |mac: &str| {
            let pending = self.pending.as_ref()?;
            (matches!(pending.from, From::Another(_)) && pending.mac == mac).then_some(pending)
        };
        let answer = parse_inbound_reply(value);
        let Some((accept, pending)) = answer.and_then(|(mac, accept)| Some((accept, asked(&mac)?)))
        else {
            return self.log(&format!(
                "an inbound answer for no request: {}",
                show(value)
            ));
        };
        if !accept {
            return self.refuse_pending("the user declined", false);
        }
        let mac = pending.mac.clone();
        match (pending.kind, pending.call) {
            (Kind::PinCode, Some(call)) => self.bus.reply_pin(call, AUTO_PIN), // as Android's confirm accept 0000
            (Kind::Passkey, Some(call)) => {
                // The registration screen has no field for the code the device shows (nor on Android).
                self.bus.reject(call, "no pass key to give", false);
                self.log(&format!(
                    "refused {mac}: the device wants a pass key typed in"
                ));
                return self.clear_pending();
            }
            (Kind::Confirm | Kind::Consent, Some(call)) => self.bus.reply_ok(call),
            _ => {} // a display has nothing to answer: the pairing goes on
        }
        // Nano read sys.gammaos.bt.inbound already, and the pass key stays shown: no clear_pending.
        let Some(pending) = self.pending.take() else {
            return;
        };
        self.bus.set_trusted(&pending.path); // a device the user registered reconnects without asking
        self.log(&format!("accepted {mac}"));
        self.accepted = Some(Accepted {
            path: pending.path,
            key: match pending.kind {
                Kind::Display => pending.key,
                _ => String::new(),
            },
            until: self.world.now() + ASK_TIMEOUT,
        });
    }

    // ---- after a wake ----

    fn on_resume(&mut self) {
        // No power.state check here: BtSleep writes the key during the wake (rank 450), while the session still says
        // "sleeping" (it writes "awake" last, at 900). A new sleep stops a reconnect through on_power_state.
        self.end_resume("a new wake");
        self.resume = Some(Resume {
            deadline: self.world.now() + RESUME_MOST,
            powering: true,
            failed: 0,
            again_at: None,
            queue: VecDeque::new(),
            sound_waits: false,
            connecting: None,
        });
        self.log("wake: powering the controller on");
        self.bus.power_on(POWER_TIMEOUT);
    }

    fn on_power_state(&mut self, value: &[u8]) {
        if value != b"sleeping" {
            return;
        }
        if self.resume.is_some() {
            // Asleep again before the reconnect was through: what was connected before is still what counts.
            self.end_resume("the device sleeps again");
        } else {
            self.remember_sound();
        }
    }

    /// The session writes "sleeping" as its first step, well before BtSleep powers the controller off.
    fn remember_sound(&mut self) {
        let mut devices = self.bus.devices().unwrap_or_default().into_iter();
        let sound = devices.find(|d| d.connected && d.paired && d.trusted && d.audio);
        // Not its path: the controller may come back under another name.
        self.sound_at_sleep = sound.map(|d| d.mac).unwrap_or_default();
    }

    /// The answer to [`Bus::power_on`].
    pub fn powered_done(&mut self, ok: bool) {
        if self.stale_powers > 0 {
            self.stale_powers -= 1; // an earlier wake's answer says nothing about this one
            return;
        }
        let Some(resume) = self.resume.as_mut().filter(|r| r.powering) else {
            return;
        };
        resume.powering = false;
        let devices = if ok { self.bus.devices() } else { None };
        let Some(devices) = devices else {
            resume.failed += 1;
            resume.again_at = Some(self.world.now() + POWER_RETRY);
            if resume.failed >= POWER_TRIES {
                self.end_resume("the controller did not power on");
            }
            return;
        };
        let mut sound = None;
        for d in devices {
            if d.mac.is_empty() || !d.paired || !d.trusted || d.connected {
                continue;
            }
            if !d.input {
                if d.mac == self.sound_at_sleep {
                    sound = Some(d.path);
                }
            } else if resume.queue.len() < MOST_RECONNECTS {
                resume.queue.push_back(d.path);
            }
        }
        resume.sound_waits = sound.is_some();
        resume.queue.extend(sound); // after the pads: it may be switched off
        self.next_connect();
    }

    fn next_connect(&mut self) {
        let Some(resume) = &mut self.resume else {
            return;
        };
        resume.connecting = None;
        // The headphones, last in the queue, keep time for their own try: many pads may be switched off, and those not
        // tried still come back when they are switched on.
        let pads = resume.queue.len().saturating_sub(1);
        let left = resume.deadline - self.world.now();
        if resume.sound_waits && pads > 0 && left < 2 * CONNECT_TIMEOUT {
            self.world.log(&format!(
                "wake: no time for {pads} more, the headphones are next"
            ));
            resume.queue.drain(..pads);
        }
        if let Some(path) = resume.queue.pop_front() {
            self.bus.connect(&path, CONNECT_TIMEOUT);
            resume.connecting = Some(path);
        } else {
            self.resume = None;
        }
    }

    /// The answer to [`Bus::connect`].
    pub fn connect_done(&mut self, path: &str, ok: bool) {
        if let Some(due) = self.stale_connects.get_mut(path) {
            *due -= 1; // an earlier wake's
            if *due == 0 {
                self.stale_connects.remove(path);
            }
            return;
        }
        let connecting = self.resume.as_ref().and_then(|r| r.connecting.as_deref());
        if connecting != Some(path) {
            return;
        }
        let how = if ok { "connected" } else { "could not connect" };
        self.log(&format!("wake: {how} {}", mac_of_path(path)));
        self.next_connect();
    }

    /// Stops a reconnect under way. An answer still due belongs to this wake, not to the next one.
    fn end_resume(&mut self, why: &str) {
        let Some(resume) = self.resume.take() else {
            return;
        };
        self.log(&format!("wake: stopped ({why})"));
        self.stale_powers += u32::from(resume.powering);
        if let Some(path) = resume.connecting {
            *self.stale_connects.entry(path).or_default() += 1;
        }
    }

    // ---- the pairing's end, and time ----

    /// The answer to [`Bus::pair`]: an error is a D-Bus error's name.
    pub fn pair_done(&mut self, path: &str, answer: Result<(), &str>) {
        if self.ours(path).is_some() {
            self.pairing_ends(answer);
        }
    }

    fn pairing_ends(&mut self, answer: Result<(), &str>) {
        let Some(pairing) = self.pairing.take() else {
            return;
        };
        let result = match answer {
            Ok(()) | Err(ALREADY_PAIRED) => "ok".into(), // what was asked for
            Err(why) => format!("error:{}", short_error(why)),
        };
        if self.asks_about_ours() {
            self.clear_pending();
        }
        self.clear_passkey();
        self.set(keys::PAIR_RESULT, &format!("{} {result}", pairing.seq));
        self.log(&format!("pair {}: {result}", pairing.mac));
    }

    /// Gives up on what is past its time.
    pub fn tick(&mut self) {
        let now = self.world.now();
        if self.pending.as_ref().is_some_and(|p| now >= p.deadline) {
            if self.asks_about_ours() {
                self.decline(); // as Android: no retry after a timeout
            }
            self.refuse_pending("no answer in time", false);
        }
        if self.accepted.as_ref().is_some_and(|a| now >= a.until) {
            self.drop_accepted();
        }
        if self.resume.as_ref().is_some_and(|r| now >= r.deadline) {
            self.end_resume("it took too long");
        }
        if let Some(resume) = &mut self.resume
            && resume.again_at.is_some_and(|at| now >= at)
        {
            resume.again_at = None;
            resume.powering = true;
            self.bus.power_on(POWER_TIMEOUT);
        }
    }

    /// The next [`Agent::tick`] that matters.
    pub fn next_deadline(&self) -> Option<Ms> {
        let resume = self.resume.as_ref();
        let times = [
            self.pending.as_ref().map(|p| p.deadline),
            self.accepted.as_ref().map(|a| a.until),
            resume.map(|r| r.deadline),
            resume.and_then(|r| r.again_at),
        ];
        times.into_iter().flatten().min()
    }
}
