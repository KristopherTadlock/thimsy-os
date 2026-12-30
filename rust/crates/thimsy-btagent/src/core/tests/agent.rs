// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The pairing agent's decisions: BlueZ's agent requests come in as calls, the agent's answers and its calls to BlueZ are
//! recorded. The wizard's side is played by writing the keys Nano's NanoMenuPS3Menu.cpp and NanoMenuSettings.cpp write,
//! then keys_changed, as the store's watcher would.

use std::cell::{Cell, RefCell};
use std::collections::BTreeMap;
use std::ops::{Deref, DerefMut};
use std::rc::Rc;

use super::FakeWorld;
use crate::core::Ms;
use crate::core::agent::*;
use crate::core::protocol::keys;

const PAD: &str = "/org/bluez/hci0/dev_11_22_33_44_55_66";
const PAD_MAC: &str = "11:22:33:44:55:66";
const PHONE: &str = "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF";
const PHONE_MAC: &str = "AA:BB:CC:DD:EE:FF";
const BUDS: &str = "/org/bluez/hci0/dev_00_00_00_00_00_01";
const SPEAKER: &str = "/org/bluez/hci0/dev_00_00_00_00_00_02";

#[derive(Default)]
struct FakeBus {
    devices: RefCell<BTreeMap<String, Device>>,
    answers: RefCell<BTreeMap<Call, String>>,
    calls: RefCell<Vec<String>>,
    pair_timeout: Cell<Ms>,
    /// BlueZ does not answer
    silent: Cell<bool>,
}

impl FakeBus {
    fn record(&self, call: Call, what: String) {
        let mut answers = self.answers.borrow_mut();
        let answer = answers.entry(call).or_default();
        if !answer.is_empty() {
            answer.push_str(" TWICE "); // a request answered twice is a bug
        }
        answer.push_str(&what);
    }

    fn call(&self, what: &str, path: &str) {
        self.calls.borrow_mut().push(format!("{what} {path}"));
    }
}

impl Bus for FakeBus {
    fn reply_pin(&self, call: Call, pin: &str) {
        self.record(call, format!("pin {pin}"));
    }
    fn reply_passkey(&self, call: Call, passkey: u32) {
        self.record(call, format!("passkey {passkey}"));
    }
    fn reply_ok(&self, call: Call) {
        self.record(call, "ok".into());
    }
    fn reject(&self, call: Call, _: &str, canceled: bool) {
        let what = if canceled { "canceled" } else { "rejected" };
        self.record(call, what.into());
    }
    fn device(&self, path: &str) -> Device {
        self.devices.borrow().get(path).cloned().unwrap_or_default()
    }
    fn devices(&self) -> Option<Vec<Device>> {
        (!self.silent.get()).then(|| self.devices.borrow().values().cloned().collect())
    }
    fn pair(&self, path: &str, timeout: Ms) {
        self.call("pair", path);
        self.pair_timeout.set(timeout);
    }
    fn cancel_pairing(&self, path: &str) {
        self.call("cancel", path);
    }
    fn set_trusted(&self, path: &str) {
        self.call("trust", path);
    }
    fn connect(&self, path: &str, _: Ms) {
        self.call("connect", path);
    }
    fn power_on(&self, _: Ms) {
        self.call("power", "on");
    }
}

struct Rig {
    bus: Rc<FakeBus>,
    world: Rc<FakeWorld>,
    agent: Agent,
}

impl Deref for Rig {
    type Target = Agent;
    fn deref(&self) -> &Agent {
        &self.agent
    }
}

impl DerefMut for Rig {
    fn deref_mut(&mut self) -> &mut Agent {
        &mut self.agent
    }
}

fn device(path: &str, name: &str) -> Device {
    Device {
        path: path.into(),
        mac: crate::core::protocol::mac_of_path(path),
        name: name.into(),
        ..Device::default()
    }
}

/// A registered pad that is off.
fn pad(path: &str) -> Device {
    Device {
        paired: true,
        trusted: true,
        input: true,
        ..device(path, "Pad")
    }
}

/// Registered headphones, or a speaker.
fn sound(path: &str, connected: bool) -> Device {
    Device {
        paired: true,
        trusted: true,
        audio: true,
        connected,
        ..device(path, "Sound")
    }
}

impl Rig {
    /// Nothing started yet.
    fn cold() -> Self {
        let bus = Rc::new(FakeBus::default());
        let world = Rc::new(FakeWorld::default());
        world.now.set(1000);
        let agent = Agent::new(bus.clone(), world.clone());
        let rig = Self { bus, world, agent };
        rig.has(device(PAD, "Pad Pro"));
        rig.has(device(PHONE, "Phone"));
        rig
    }

    fn new() -> Self {
        let mut rig = Self::cold();
        rig.start();
        rig
    }

    fn has(&self, device: Device) {
        let path = device.path.clone();
        self.bus.devices.borrow_mut().insert(path, device);
    }

    /// Nano writes a key; the store's watcher wakes the agent.
    fn nano(&mut self, key: &str, value: &str) {
        self.world.put(key, value);
        self.keys_changed();
    }

    fn key(&self, key: &str) -> String {
        self.world.text(key)
    }

    /// Nano's Linux btWizPair: pair_cmd, with the mode and its PIN.
    fn register(&mut self, seq: u64, mode: &str) {
        self.nano(keys::PAIR_CMD, &format!("{seq}\t{PAD_MAC}\t{mode}"));
    }

    /// The wizard's Yes for the phone.
    fn accept_phone(&mut self) {
        self.nano(keys::INBOUND_REPLY, &format!("{PHONE_MAC} accept"));
    }

    fn reject_phone(&mut self) {
        self.nano(keys::INBOUND_REPLY, &format!("{PHONE_MAC} reject"));
    }

    fn answer(&self, call: Call) -> String {
        let answers = self.bus.answers.borrow();
        answers.get(&call).cloned().unwrap_or_default()
    }

    fn calls(&self) -> Vec<String> {
        self.bus.calls.borrow().clone()
    }

    fn last_call(&self) -> String {
        self.calls().pop().unwrap_or_default()
    }

    fn pass(&mut self, time: Ms) {
        self.world.pass(time);
    }

    fn pass_and_tick(&mut self, time: Ms) {
        self.pass(time);
        self.tick();
    }
}

#[test]
fn start_ignores_an_old_command_and_clears_a_stale_question() {
    let mut r = Rig::cold();
    r.world.put(keys::PAIR_CMD, &format!("4\t{PAD_MAC}\task")); // from before a restart
    r.world.put(keys::PAIR_REQUEST, "9\t2\t123456");
    r.world.put(keys::READY, "1");
    r.start();
    r.keys_changed();
    assert!(r.calls().is_empty());
    assert!(!r.is_pairing());
    assert_eq!(r.key(keys::PAIR_REQUEST), "");
    assert_eq!(r.key(keys::READY), "");
    r.set_registered(true);
    assert_eq!(r.key(keys::READY), "1");
    r.released();
    assert_eq!(r.key(keys::READY), "");
}

#[test]
fn ask_mode_sends_each_question_to_the_wizard() {
    let mut r = Rig::new();
    r.register(1, "ask");
    assert_eq!(r.calls(), [format!("pair {PAD}")]);
    assert_eq!(r.bus.pair_timeout.get(), PAIR_ASK_TIMEOUT);
    // Nano's kBtAskPairMs: the result comes before it gives up.
    const { assert!(PAIR_ASK_TIMEOUT < 320_000) };
    assert_eq!(r.key(keys::PAIR_RESULT), "1 pairing");

    // Numeric comparison: the wizard's WS_BT_PAIR_CONFIRM, answered "<seq> confirm".
    r.request_confirmation(10, PAD, 4321);
    assert_eq!(r.key(keys::PAIR_REQUEST), "1\t2\t004321");
    assert_eq!(r.answer(10), "");
    r.nano(keys::PAIR_REPLY, "1 confirm");
    assert_eq!(r.answer(10), "ok");
    assert_eq!(r.key(keys::PAIR_REQUEST), "");
    assert_eq!(r.key(keys::PAIR_REPLY), "");

    // A PIN (WS_BT_PASSKEY with its 0000 default) and a pass key (WS_BT_PASSKEY_ENTRY).
    r.request_pin_code(11, PAD);
    assert_eq!(r.key(keys::PAIR_REQUEST), "2\t0\t");
    r.nano(keys::PAIR_REPLY, "2 pin 1234");
    assert_eq!(r.answer(11), "pin 1234");
    r.request_passkey(12, PAD);
    assert_eq!(r.key(keys::PAIR_REQUEST), "3\t1\t");
    r.nano(keys::PAIR_REPLY, "3 pin 012345");
    assert_eq!(r.answer(12), "passkey 12345");

    // A code to type on the device: shown on "Registering...", nothing asked.
    r.display_passkey(PAD, 77);
    assert_eq!(r.key(keys::PASSKEY), "000077");
    assert_eq!(r.key(keys::PK_VARIANT), "4");
    assert!(r.display_pin_code(PAD, "471100")); // an old keyboard
    assert_eq!(r.key(keys::PASSKEY), "471100");
    assert_eq!(r.key(keys::PK_VARIANT), "5");

    r.pair_done(PAD, Ok(()));
    assert_eq!(r.key(keys::PAIR_RESULT), "1 ok");
    assert_eq!(r.key(keys::PASSKEY), "");
    assert!(!r.is_pairing());
}

#[test]
fn an_answer_to_an_old_question_is_dropped() {
    let mut r = Rig::new();
    r.register(1, "ask");
    r.request_confirmation(10, PAD, 1);
    r.nano(keys::PAIR_REPLY, "7 confirm"); // not this question's number
    assert_eq!(r.answer(10), "");
    assert_eq!(r.key(keys::PAIR_REPLY), "");
    assert!(r.is_asking());
    r.nano(keys::PAIR_REPLY, "1 pin 1234"); // the wrong kind of answer refuses
    assert_eq!(r.answer(10), "rejected");
}

#[test]
fn back_cancels_the_pairing() {
    let mut r = Rig::new();
    r.register(1, "ask");
    r.request_confirmation(10, PAD, 1);
    r.nano(keys::PAIR_REPLY, "cancel"); // Back on WS_BT_REGISTERING
    assert_eq!(r.answer(10), "canceled");
    assert_eq!(r.last_call(), format!("cancel {PAD}"));
    assert_eq!(r.key(keys::PAIR_REQUEST), "");
    assert_eq!(r.key(keys::PAIR_REPLY), "");
    // A question after Back is refused at once.
    r.request_pin_code(11, PAD);
    assert_eq!(r.answer(11), "canceled");
    r.pair_done(PAD, Err("org.bluez.Error.AuthenticationCanceled"));
    assert_eq!(r.key(keys::PAIR_RESULT), "1 error:AuthenticationCanceled");
}

#[test]
fn back_before_the_first_question() {
    let mut r = Rig::new();
    r.register(1, "ask");
    r.nano(keys::PAIR_REPLY, "cancel");
    assert_eq!(r.last_call(), format!("cancel {PAD}"));
    r.request_confirmation(10, PAD, 1);
    assert_eq!(r.answer(10), "canceled");
    assert_eq!(r.key(keys::PAIR_REQUEST), "");
}

#[test]
fn a_question_nobody_answers_is_refused_after_a_minute() {
    let mut r = Rig::new();
    r.register(1, "ask");
    r.request_confirmation(10, PAD, 1);
    assert_eq!(r.next_deadline(), Some(r.world.now.get() + ASK_TIMEOUT));
    r.pass_and_tick(ASK_TIMEOUT - 1);
    assert_eq!(r.answer(10), "");
    r.pass_and_tick(1);
    assert_eq!(r.answer(10), "rejected");
    assert_eq!(r.key(keys::PAIR_REQUEST), "");
    assert_eq!(r.next_deadline(), None);
}

#[test]
fn bluez_withdrawing_a_question_clears_it() {
    let mut r = Rig::new();
    r.register(1, "ask");
    r.request_confirmation(10, PAD, 1);
    r.cancel();
    assert_eq!(r.answer(10), ""); // no reply is due
    assert_eq!(r.key(keys::PAIR_REQUEST), "");
    assert!(!r.is_asking());
}

#[test]
fn pin_and_auto_modes_answer_themselves() {
    let mut r = Rig::new();
    r.register(1, "pin\t8888");
    assert_eq!(r.bus.pair_timeout.get(), PAIR_TIMEOUT);
    const { assert!(PAIR_TIMEOUT < 60_000) }; // Nano's kBtPairMs
    r.request_pin_code(1, PAD);
    assert_eq!(r.answer(1), "pin 8888");
    r.request_passkey(2, PAD);
    assert_eq!(r.answer(2), "passkey 8888");
    r.request_confirmation(3, PAD, 5);
    assert_eq!(r.answer(3), "ok");
    assert_eq!(r.key(keys::PAIR_REQUEST), ""); // nothing asked
    r.pair_done(PAD, Err("org.bluez.Error.AlreadyExists"));
    assert_eq!(r.key(keys::PAIR_RESULT), "1 ok");

    r.register(2, "auto");
    r.request_pin_code(4, PAD);
    assert_eq!(r.answer(4), "pin 0000");
    r.request_passkey(5, PAD);
    assert_eq!(r.answer(5), "rejected"); // no pass key to give
    r.request_authorization(6, PAD);
    assert_eq!(r.answer(6), "ok");
}

#[test]
fn pair_commands_the_agent_cannot_run() {
    let mut r = Rig::new();
    r.nano(keys::PAIR_CMD, "5\t00:00:00:00:00:01\tauto"); // BlueZ does not know it
    assert_eq!(r.key(keys::PAIR_RESULT), "5 error:unknown device");
    r.register(6, "auto");
    r.register(7, "auto"); // one at a time
    assert_eq!(r.key(keys::PAIR_RESULT), "7 error:busy");
    r.nano(keys::PAIR_CMD, "8\tnot a mac\tauto");
    assert_eq!(r.key(keys::PAIR_RESULT), "7 error:busy"); // ignored
}

#[test]
fn inbound_only_while_receiving() {
    let mut r = Rig::new();
    r.request_confirmation(1, PHONE, 123_456);
    assert_eq!(r.answer(1), "rejected");
    assert_eq!(r.key(keys::INBOUND), "");
    r.request_authorization(2, PHONE);
    assert_eq!(r.answer(2), "rejected");
    assert!(!r.display_pin_code(PHONE, "1234"));
}

#[test]
fn inbound_accepted_through_the_wizard() {
    let mut r = Rig::new();
    r.nano(keys::INBOUND_OPEN, "1"); // btWizStartReceive
    r.request_confirmation(1, PHONE, 123_456);
    assert_eq!(
        r.key(keys::INBOUND),
        format!("{PHONE_MAC}\tPhone\t2\t123456")
    );
    assert_eq!(r.answer(1), "");
    // A second device meanwhile: busy.
    r.request_authorization(2, PAD);
    assert_eq!(r.answer(2), "rejected");
    // The wizard reads and clears the key, then the user says Yes (btConfirmInbound).
    r.world.put(keys::INBOUND, "");
    r.accept_phone();
    assert_eq!(r.answer(1), "ok");
    assert_eq!(r.last_call(), format!("trust {PHONE}"));
    assert_eq!(r.key(keys::INBOUND_REPLY), "");
    assert!(!r.is_asking());
    // Its profiles may connect now.
    r.authorize_service(3, PHONE, "0000110a-0000-1000-8000-00805f9b34fb");
    assert_eq!(r.answer(3), "ok");
}

/// The wizard's Yes: WS_BT_INBOUND_PAIRING runs btWizStopReceive (inbound_open=0, inbound cleared), then
/// btWizInboundAcceptAsync sends the accept from its worker.
#[test]
fn inbound_yes_closes_the_screen_before_the_accept() {
    let mut r = Rig::new();
    r.nano(keys::INBOUND_OPEN, "1");
    r.request_confirmation(1, PHONE, 123_456);
    r.world.put(keys::INBOUND, "");
    r.nano(keys::INBOUND_OPEN, "0");
    r.pass_and_tick(200);
    r.accept_phone();
    assert_eq!(r.answer(1), "ok");
    // The acceptance ends by itself.
    assert_eq!(r.next_deadline(), Some(r.world.now.get() + ASK_TIMEOUT));
}

#[test]
fn inbound_pin_is_the_default_0000() {
    let mut r = Rig::new();
    r.nano(keys::INBOUND_OPEN, "1");
    r.request_pin_code(1, PHONE);
    assert_eq!(r.key(keys::INBOUND), format!("{PHONE_MAC}\tPhone\t0\t"));
    r.accept_phone();
    assert_eq!(r.answer(1), "pin 0000");
}

#[test]
fn inbound_rejected_or_left() {
    let mut r = Rig::new();
    r.nano(keys::INBOUND_OPEN, "1");
    r.request_authorization(1, PHONE);
    r.reject_phone();
    assert_eq!(r.answer(1), "rejected");
    assert_eq!(r.key(keys::INBOUND), ""); // the agent takes back what the wizard did not read

    r.request_authorization(2, PHONE);
    r.nano(keys::INBOUND_REPLY, &format!("{PAD_MAC} accept")); // another device: nothing
    assert_eq!(r.answer(2), "");
    r.nano(keys::INBOUND_OPEN, "0"); // btWizStopReceive (Back)
    assert_eq!(r.answer(2), ""); // the Yes path leaves the screen first
    assert_eq!(r.next_deadline(), Some(r.world.now.get() + LEAVE_GRACE));
    r.pass_and_tick(LEAVE_GRACE);
    assert_eq!(r.answer(2), "rejected");

    // A code shown for a device the user then refuses: the pairing is cancelled.
    r.nano(keys::INBOUND_OPEN, "1");
    r.display_passkey(PHONE, 42);
    assert_eq!(
        r.key(keys::INBOUND),
        format!("{PHONE_MAC}\tPhone\t4\t000042")
    );
    assert_eq!(r.key(keys::PASSKEY), "000042");
    r.reject_phone();
    assert_eq!(r.last_call(), format!("cancel {PHONE}"));
}

#[test]
fn inbound_passkey_entry_cannot_be_answered() {
    let mut r = Rig::new();
    r.nano(keys::INBOUND_OPEN, "1");
    r.request_passkey(1, PHONE);
    assert_eq!(r.key(keys::INBOUND), format!("{PHONE_MAC}\tPhone\t1\t"));
    r.accept_phone();
    assert_eq!(r.answer(1), "rejected");
}

#[test]
fn services_of_registered_devices_only() {
    let mut r = Rig::new();
    r.authorize_service(1, PHONE, "x");
    assert_eq!(r.answer(1), "rejected");
    r.has(Device {
        paired: true,
        ..device(PHONE, "Phone")
    });
    r.authorize_service(2, PHONE, "x");
    assert_eq!(r.answer(2), "ok");
    r.register(1, "auto");
    r.authorize_service(3, PAD, "x"); // the device being paired
    assert_eq!(r.answer(3), "ok");
}

#[test]
fn wake_reconnects_trusted_input_devices() {
    let mut r = Rig::new();
    let other = "/org/bluez/hci0/dev_11_22_33_44_55_77";
    r.has(pad(PAD));
    r.has(pad(other));
    r.has(Device {
        connected: true,
        ..pad("/org/bluez/hci0/dev_11_22_33_44_55_88")
    });
    r.has(Device {
        trusted: false,
        ..pad("/org/bluez/hci0/dev_11_22_33_44_55_99")
    });
    // Accepted in Receive (so trusted), but its pairing did not go through.
    r.has(Device {
        paired: false,
        ..pad("/org/bluez/hci0/dev_11_22_33_44_55_AA")
    });
    r.has(Device {
        input: false, // a speaker
        ..pad(PHONE)
    });
    r.nano(keys::RESUME, "1");
    assert_eq!(r.calls(), ["power on"]);
    r.powered_done(true);
    assert_eq!(r.last_call(), format!("connect {PAD}"));
    r.connect_done(PAD, false);
    assert_eq!(r.last_call(), format!("connect {other}"));
    r.connect_done(other, true);
    assert_eq!(r.calls().len(), 3); // nothing else to connect
    assert_eq!(r.next_deadline(), None);
}

/// The pads of sixteen players, and nothing else.
fn sixteen_pads(r: &Rig) -> Vec<String> {
    r.bus.devices.borrow_mut().clear();
    let path = |i| format!("/org/bluez/hci0/dev_02_00_00_00_00_{i}");
    let pads: Vec<_> = (10..26).map(path).collect();
    pads.iter().for_each(|path| r.has(pad(path)));
    pads
}

/// Every one of sixteen players' pads is tried, not the first four, for as long as the 40 s last.
#[test]
fn wake_reconnects_every_players_pad() {
    let mut r = Rig::new();
    let pads = sixteen_pads(&r);
    r.nano(keys::RESUME, "1");
    r.powered_done(true);
    for (i, path) in pads.iter().enumerate() {
        assert_eq!(r.last_call(), format!("connect {path}"));
        r.connect_done(path, i % 2 == 0); // one that is off does not hold up the next
    }
    assert_eq!(r.calls().len(), 17);
    assert_eq!(r.next_deadline(), None);
    // The time still ends it: no connect after the 40 s, however many are left.
    r.nano(keys::RESUME, "2");
    r.powered_done(true);
    assert_eq!(r.last_call(), format!("connect {}", pads[0]));
    r.pass_and_tick(RESUME_MOST);
    r.connect_done(&pads[0], true);
    assert_eq!(r.last_call(), format!("connect {}", pads[0]));
    assert_eq!(r.next_deadline(), None);
}

#[test]
fn wake_stops_on_sleep_or_timeout() {
    let mut r = Rig::new();
    r.has(pad(PAD));
    r.nano(keys::RESUME, "1");
    r.powered_done(true);
    assert_eq!(r.last_call(), format!("connect {PAD}"));
    r.nano(keys::POWER_STATE, "sleeping");
    r.connect_done(PAD, true);
    assert_eq!(r.calls().len(), 2);

    // The next wake's resume comes while the session still says "sleeping" (BtSleep runs before power.state=awake): it
    // powers on all the same.
    r.nano(keys::RESUME, "2");
    assert_eq!(r.calls().len(), 3);
    assert_eq!(r.last_call(), "power on");
    r.powered_done(false);
    r.nano(keys::POWER_STATE, "awake");
    r.nano(keys::RESUME, "3");
    assert_eq!(r.last_call(), "power on");
    assert_eq!(r.next_deadline(), Some(r.world.now.get() + RESUME_MOST));
    r.pass_and_tick(RESUME_MOST);
    r.powered_done(true); // too late: ignored
    assert_eq!(r.last_call(), "power on");
    // A controller that did not power on connects nothing.
    r.nano(keys::RESUME, "4");
    r.powered_done(false);
    assert_eq!(r.last_call(), "power on");
}

/// PR 160: a Bluetooth stick beside the built-in controller. bluetoothctl scans with whichever one BlueZ lists first, so
/// the device Nano asks for may be known to the other one only, or to both.
#[test]
fn the_controller_that_found_the_device_pairs_it() {
    let on_stick = "/org/bluez/hci1/dev_11_22_33_44_55_66";
    let phone = device(PHONE, "Phone");
    let new = |path| device(path, "Pad");
    let paired = |path| Device {
        paired: true,
        ..device(path, "Pad")
    };
    let known = [phone.clone(), new(on_stick)];
    assert_eq!(device_to_pair(&known, PAD_MAC), Some(on_stick));
    assert_eq!(device_to_pair(&known, "aa:bb:cc:dd:ee:ff"), Some(PHONE));
    // Registered with the built-in one before.
    let known = [paired(PAD), new(on_stick)];
    assert_eq!(device_to_pair(&known, PAD_MAC), Some(on_stick));
    let known = [paired(PAD), paired(on_stick)];
    assert_eq!(device_to_pair(&known, PAD_MAC), Some(PAD));
    assert_eq!(device_to_pair(&[phone], PAD_MAC), None);
    assert_eq!(device_to_pair(&[], PAD_MAC), None);
}

#[test]
fn a_failed_registration_waits_longer_each_time() {
    assert_eq!(next_retry(0), 2000);
    assert_eq!(next_retry(2000), 4000);
    assert_eq!(next_retry(8000), 16000);
    assert_eq!(next_retry(16000), 30000);
    assert_eq!(next_retry(30000), 30000);
}

#[test]
fn a_pair_command_while_bluez_is_silent_is_answered() {
    let mut r = Rig::new();
    r.bus.silent.set(true);
    r.register(1, "ask");
    assert_eq!(r.key(keys::PAIR_RESULT), "1 error:no answer");
    assert!(!r.is_pairing());
    r.bus.silent.set(false);
    r.register(2, "ask");
    assert_eq!(r.key(keys::PAIR_RESULT), "2 pairing");
}

#[test]
fn a_controller_that_comes_back_late_after_a_wake_is_asked_again() {
    let mut r = Rig::new();
    r.has(pad(PAD));
    r.nano(keys::RESUME, "1");
    r.powered_done(false); // the controller is not there yet
    assert_eq!(r.next_deadline(), Some(r.world.now.get() + POWER_RETRY));
    r.tick();
    assert_eq!(r.calls().len(), 1);
    r.pass_and_tick(POWER_RETRY);
    assert_eq!(r.calls(), ["power on", "power on"]);
    r.bus.silent.set(true); // on, but the list of devices does not come: the same again
    r.powered_done(true);
    r.bus.silent.set(false);
    r.pass_and_tick(POWER_RETRY);
    r.powered_done(true);
    assert_eq!(r.last_call(), format!("connect {PAD}"));
    r.connect_done(PAD, true);
    assert_eq!(r.next_deadline(), None);

    // A controller that never comes back: POWER_TRIES, then nothing more.
    r.bus.calls.borrow_mut().clear();
    r.nano(keys::RESUME, "2");
    for _ in 0..POWER_TRIES {
        r.powered_done(false);
        r.pass_and_tick(POWER_RETRY);
    }
    assert_eq!(r.calls().len(), POWER_TRIES as usize);
    assert_eq!(r.next_deadline(), None);
}

/// The headphones that played when the device went to sleep come back after the pads, as Android's stack brings back the
/// last ones when it turns Bluetooth on. Others that are registered do not.
#[test]
fn wake_reconnects_the_headphones_connected_at_the_sleep() {
    let mut r = Rig::new();
    r.has(pad(PAD));
    r.has(sound(SPEAKER, false));
    r.has(sound(BUDS, true));
    r.nano(keys::POWER_STATE, "sleeping");
    assert!(r.calls().is_empty());
    r.has(sound(BUDS, false));
    r.nano(keys::RESUME, "1");
    r.powered_done(true);
    r.nano(keys::POWER_STATE, "awake");
    assert_eq!(r.last_call(), format!("connect {PAD}"));
    // Asleep again before their turn: they are still the ones to bring back.
    r.nano(keys::POWER_STATE, "sleeping");
    r.connect_done(PAD, false); // the first wake's try, ended by the sleep
    r.nano(keys::RESUME, "2");
    r.powered_done(true);
    r.nano(keys::POWER_STATE, "awake");
    r.connect_done(PAD, false);
    assert_eq!(r.last_call(), format!("connect {BUDS}"));
    r.connect_done(BUDS, true);
    assert_eq!(r.next_deadline(), None);

    // Switched off by the user since: a sleep with none connected brings none back.
    r.nano(keys::POWER_STATE, "sleeping");
    r.nano(keys::RESUME, "3");
    r.powered_done(true);
    r.connect_done(PAD, false);
    assert_eq!(r.last_call(), format!("connect {PAD}"));
    assert_eq!(r.next_deadline(), None);
}

/// Sixteen registered pads that are all switched off take 8 s each: the headphones still get their try within the 40 s.
/// Without headphones to bring back, the pads have all of the time.
#[test]
fn wake_keeps_time_for_the_headphones() {
    let mut r = Rig::new();
    sixteen_pads(&r);
    r.has(sound(BUDS, true));
    // Every try takes its whole time; what was tried until the agent stops.
    let wake = |r: &mut Rig, value| {
        r.bus.calls.borrow_mut().clear();
        r.nano(keys::RESUME, value);
        r.powered_done(true);
        r.nano(keys::POWER_STATE, "awake");
        let mut tried = Vec::new();
        while r.next_deadline().is_some() && tried.len() < 20 {
            let path = r.last_call().strip_prefix("connect ").unwrap().to_owned();
            r.pass(CONNECT_TIMEOUT);
            r.connect_done(&path, false);
            r.tick();
            tried.push(path);
        }
        tried
    };
    r.nano(keys::POWER_STATE, "sleeping");
    r.has(sound(BUDS, false));
    let tried = wake(&mut r, "1");
    assert_eq!(tried.len(), 5);
    assert_eq!(tried[4], BUDS);

    r.nano(keys::POWER_STATE, "sleeping"); // nothing connected now, so no headphones to bring back
    let tried = wake(&mut r, "2");
    assert_eq!(tried.len(), 5);
    assert!(!tried.iter().any(|path| path == BUDS));
}

/// Registering a pad was left running (Home held), Receive was opened and shows a phone's question when the pad asks: the
/// phone keeps its question, and each of the two calls gets one answer.
#[test]
fn a_pads_question_does_not_replace_the_phones_on_screen() {
    let mut r = Rig::new();
    r.register(1, "ask");
    r.nano(keys::INBOUND_OPEN, "1");
    r.request_confirmation(1, PHONE, 123_456);
    r.request_confirmation(2, PAD, 5);
    assert_eq!(r.answer(2), "rejected");
    assert_eq!(r.key(keys::PAIR_REQUEST), "");
    r.accept_phone();
    assert_eq!(r.answer(1), "ok");
}

#[test]
fn a_second_question_of_one_pairing_answers_the_first() {
    let mut r = Rig::new();
    r.register(1, "ask");
    r.request_pin_code(1, PAD);
    r.request_confirmation(2, PAD, 5);
    assert_eq!(r.answer(1), "rejected");
    assert_eq!(r.key(keys::PAIR_REQUEST), "2\t2\t000005");
    r.nano(keys::PAIR_REPLY, "2 confirm");
    assert_eq!(r.answer(2), "ok");
}

/// Back, then the device's next question: refused in every mode, and none of its services connects.
#[test]
fn nothing_is_answered_for_a_pairing_after_back() {
    let mut r = Rig::new();
    for (seq, mode) in (1..).zip(["ask", "pin\t1234", "auto"]) {
        let call = 10 * seq;
        r.register(seq, mode);
        r.nano(keys::PAIR_REPLY, "cancel");
        r.request_pin_code(call, PAD);
        r.request_passkey(call + 1, PAD);
        r.request_confirmation(call + 2, PAD, 5);
        r.request_authorization(call + 3, PAD);
        for c in call..call + 4 {
            assert_eq!(r.answer(c), "canceled", "{mode} {c}");
        }
        r.authorize_service(call + 4, PAD, "x");
        assert_eq!(r.answer(call + 4), "rejected", "{mode}");
        r.display_passkey(PAD, 77);
        assert!(!r.display_pin_code(PAD, "1234"));
        assert_eq!(r.key(keys::PASSKEY), "", "{mode}");
        r.pair_done(PAD, Err("org.bluez.Error.AuthenticationCanceled"));
    }
    r.register(9, "auto"); // the next registration is not touched by it
    r.request_authorization(90, PAD);
    assert_eq!(r.answer(90), "ok");
}

/// A keyboard registered through Receive: BlueZ shows its code again for each key typed on it.
#[test]
fn typing_the_code_on_an_accepted_keyboard_keeps_its_pairing() {
    let mut r = Rig::new();
    r.nano(keys::INBOUND_OPEN, "1");
    r.display_passkey(PHONE, 42);
    r.world.put(keys::INBOUND, "");
    r.nano(keys::INBOUND_OPEN, "0");
    r.accept_phone();
    for _ in 0..6 {
        r.pass_and_tick(20_000); // a slow typist: two minutes in all
        r.display_passkey(PHONE, 42);
    }
    assert_eq!(r.calls(), [format!("trust {PHONE}")]); // no cancel
    assert_eq!(r.key(keys::PASSKEY), "000042");
    assert_eq!(r.key(keys::INBOUND), ""); // not asked about again
    // Over: its code does not stay for the next registration's screen.
    r.pass_and_tick(ASK_TIMEOUT);
    assert_eq!(r.key(keys::PASSKEY), "");
    assert_eq!(r.key(keys::PK_VARIANT), "");
    assert_eq!(r.next_deadline(), None);
}

/// The keyboard's pairing failed and the player opens Receive again within the minute: asked about anew.
#[test]
fn receive_opened_again_asks_about_the_same_device() {
    let mut r = Rig::new();
    r.nano(keys::INBOUND_OPEN, "1");
    r.display_passkey(PHONE, 42);
    r.nano(keys::INBOUND_OPEN, "0");
    r.accept_phone();
    r.nano(keys::INBOUND_OPEN, "1");
    r.display_passkey(PHONE, 43);
    assert_eq!(
        r.key(keys::INBOUND),
        format!("{PHONE_MAC}\tPhone\t4\t000043")
    );
    assert!(r.is_asking());
}

/// A phone the player accepted and deleted later is not let in on the old Yes.
#[test]
fn an_accepted_device_that_was_deleted_is_refused() {
    let mut r = Rig::new();
    let phone = |paired| Device {
        paired,
        ..device(PHONE, "Phone")
    };
    r.nano(keys::INBOUND_OPEN, "1");
    r.request_confirmation(1, PHONE, 123_456);
    r.nano(keys::INBOUND_OPEN, "0");
    r.accept_phone();
    r.has(phone(true));
    r.authorize_service(2, PHONE, "x");
    assert_eq!(r.answer(2), "ok");
    r.has(phone(false));
    r.authorize_service(3, PHONE, "x");
    assert_eq!(r.answer(3), "rejected");

    // Accepted, but its pairing never went through: the Yes ends after a minute.
    r.nano(keys::INBOUND_OPEN, "1");
    r.request_confirmation(4, PHONE, 123_456);
    r.nano(keys::INBOUND_OPEN, "0");
    r.accept_phone();
    r.pass_and_tick(ASK_TIMEOUT - 1);
    r.authorize_service(5, PHONE, "x");
    assert_eq!(r.answer(5), "ok");
    r.pass_and_tick(1);
    r.authorize_service(6, PHONE, "x");
    assert_eq!(r.answer(6), "rejected");
}

/// "Enter this pass key on the device" must not show a refused or withdrawn device's code.
#[test]
fn a_refused_devices_code_goes_with_it() {
    let mut r = Rig::new();
    r.nano(keys::INBOUND_OPEN, "1");
    r.display_passkey(PHONE, 42);
    r.reject_phone();
    assert_eq!(r.key(keys::PASSKEY), "");
    r.display_passkey(PHONE, 43);
    r.cancel();
    assert_eq!(r.key(keys::PASSKEY), "");
    r.display_passkey(PHONE, 44);
    r.pass_and_tick(ASK_TIMEOUT);
    assert_eq!(r.key(keys::PASSKEY), "");
    assert_eq!(r.key(keys::PK_VARIANT), "");
}

#[test]
fn start_clears_what_a_killed_agent_left_on_screen() {
    let mut r = Rig::cold();
    let left = [
        (keys::INBOUND, "AA:BB:CC:DD:EE:FF\tPhone\t4\t000042"),
        (keys::PASSKEY, "000042"),
        (keys::PK_VARIANT, "4"),
        (keys::PAIR_REPLY, "1 confirm"),
    ];
    for (key, value) in left {
        r.world.put(key, value);
    }
    r.start();
    for (key, _) in left {
        assert_eq!(r.key(key), "", "{key}");
    }
}

/// Two sleeps in quick succession: what the first wake asked for is answered during the second.
#[test]
fn an_earlier_wakes_answers_do_not_count_for_the_next() {
    let mut r = Rig::new();
    r.has(pad(PAD));
    r.nano(keys::RESUME, "1");
    r.nano(keys::POWER_STATE, "sleeping");
    r.nano(keys::RESUME, "2");
    r.powered_done(true); // the first wake's: the controller is not on yet
    assert_eq!(r.calls(), ["power on", "power on"]);
    r.powered_done(true);
    assert_eq!(r.last_call(), format!("connect {PAD}"));
    r.nano(keys::POWER_STATE, "awake");
    r.nano(keys::POWER_STATE, "sleeping");
    r.nano(keys::RESUME, "3");
    r.powered_done(true);
    assert_eq!(r.calls().len(), 5);
    r.connect_done(PAD, false); // the second wake's: the third's try goes on
    assert!(r.next_deadline().is_some());
    r.connect_done(PAD, true);
    assert_eq!(r.next_deadline(), None);
}

/// Bluetooth switched off while a pairing still runs (the wizard was closed on it): Nano is told at once. It would wait
/// its 320 s for the result, and Register would start no other pairing until then.
#[test]
fn an_agent_that_stops_ends_the_pairing() {
    let mut r = Rig::new();
    r.set_registered(true);
    r.register(3, "ask");
    r.request_confirmation(10, PAD, 1);
    r.stop();
    assert_eq!(r.key(keys::PAIR_RESULT), "3 error:Stopped");
    assert_eq!(r.key(keys::PAIR_REQUEST), "");
    assert_eq!(r.key(keys::READY), "");
    assert!(!r.is_pairing());
    assert!(!r.is_asking());
}

#[test]
fn an_agent_that_stops_keeps_the_last_result() {
    let mut r = Rig::new();
    r.register(1, "ask");
    r.pair_done(PAD, Ok(()));
    r.stop();
    assert_eq!(r.key(keys::PAIR_RESULT), "1 ok");
}

/// The agent was killed in a pairing: the next one says that it failed. A pairing that ended keeps its result.
#[test]
fn start_fails_the_pairing_a_killed_agent_left() {
    let mut r = Rig::cold();
    r.world.put(keys::PAIR_CMD, &format!("4\t{PAD_MAC}\task"));
    r.world.put(keys::PAIR_RESULT, "4 pairing");
    r.start();
    r.keys_changed();
    assert_eq!(r.key(keys::PAIR_RESULT), "4 error:Stopped");
    assert!(r.calls().is_empty());
    r.world.put(keys::PAIR_RESULT, "4 ok");
    r.start();
    assert_eq!(r.key(keys::PAIR_RESULT), "4 ok");
}

/// Back right after Register: the agent sees the command and the "cancel" in one look.
#[test]
fn back_seen_together_with_the_command_cancels_it() {
    let mut r = Rig::new();
    r.world.put(keys::PAIR_REPLY, "cancel");
    r.register(1, "ask");
    assert_eq!(r.calls(), [format!("pair {PAD}"), format!("cancel {PAD}")]);
    r.request_confirmation(10, PAD, 1);
    assert_eq!(r.answer(10), "canceled");
}

/// No to "Do the codes match?", or Back on a question: "<seq> cancel".
#[test]
fn a_no_to_a_question_refuses_the_pairing() {
    let mut r = Rig::new();
    r.register(1, "ask");
    r.request_confirmation(10, PAD, 123_456);
    r.nano(keys::PAIR_REPLY, "1 cancel");
    assert_eq!(r.answer(10), "rejected");
    assert_eq!(r.key(keys::PAIR_REQUEST), "");
    r.request_authorization(11, PAD);
    assert_eq!(r.answer(11), "canceled");
    r.authorize_service(12, PAD, "x");
    assert_eq!(r.answer(12), "rejected");
}
