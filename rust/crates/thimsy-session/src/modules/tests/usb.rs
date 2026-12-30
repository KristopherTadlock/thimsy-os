// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Usb module over a fake system side: supported only with a gadget block and its UDC; nothing before Nano's first
//! frame; a computer gets the slots bound, a config, a responder and a bind; the UDC's state makes it connected; drives
//! that come and go while connected are bound and told to the responder, a full queue is tried again; unplug, the
//! responder's end, sleep and usb:transfer:on; an eject that lets the slot go first, or finds it busy; a connection a
//! session before left, adopted; a gadget that is not there yet, looked for a while and at each event; what a computer
//! copied, written out when it goes, without waiting for it.

use std::cell::{Cell, RefCell};
use std::io::{self, PipeWriter};
use std::os::fd::OwnedFd;
use std::os::unix::fs::MetadataExt;
use std::rc::Rc;

use thimsy_base::boot_marks::DEFERRED_DONE_KEY;

use crate::core::module::{Context, SleepPhase, SpawnSpec};
use crate::core::usb_gadget::*;
use crate::core::{Ms, NEVER};
use crate::io::proc::Start;
use crate::io::usb::{ReleaseResult, SendResult, UsbIo};
use crate::modules::usb::Usb;
use crate::testing::{Rig, text, uevent};

const ARC: &str = r#"{"model":"Anbernic RG ARC-D","usb":{"gadget":{"udc":"fcc00000.usb","role":"peripheral","cable":"extcon","max_speed":"high-speed"}}}"#;
/// A device whose cable is its UDC's state.
const FROM_UDC: &str = r#"{"model":"Some Unit","usb":{"gadget":{"udc":"fcc00000.usb","role":"peripheral","cable":"udc","max_speed":"high-speed"}}}"#;

/// What the fake is told to do, and what it was asked.
struct State {
    udc_present: Cell<bool>,
    prepare_ok: Cell<bool>,
    udc: Cell<&'static str>,
    extcon: Cell<&'static str>,
    bind_result: Cell<BindResult>,
    send_again: Cell<u32>,
    busy_releases: Cell<u32>,
    release_result: Cell<ReleaseResult>,
    paused: Cell<Ms>,
    live: Cell<Option<i32>>,
    /// A session before left its debug link up.
    debug_link_left: Cell<bool>,
    exit_write: RefCell<Option<PipeWriter>>,
    fail_write_out: Cell<bool>,
    /// The devices written out, in order, each with the number of its child among those started
    write_outs: RefCell<Vec<(String, usize)>>,
    children: Cell<usize>,
    kept: RefCell<String>,
    last_line: Cell<&'static str>,
    prepared: RefCell<String>,
    conf: RefCell<String>,
    calls: RefCell<Vec<String>>,
    /// As the last bind_slot of each slot asked
    bound_read_only: Cell<[bool; SLOT_COUNT]>,
    /// The drive has another mount than the slot's bind.
    mounted_anew: Cell<[bool; SLOT_COUNT]>,
}

impl Default for State {
    fn default() -> Self {
        Self {
            udc_present: Cell::new(true),
            prepare_ok: Cell::new(true),
            udc: Cell::new("not attached"),
            extcon: Cell::new("USB=0\nUSB-HOST=0\nSDP=0\nCDP=0\nDCP=0\n"),
            bind_result: Cell::new(BindResult::Ok),
            send_again: Cell::default(),
            busy_releases: Cell::default(),
            release_result: Cell::new(ReleaseResult::Ok),
            paused: Cell::default(),
            live: Cell::default(),
            debug_link_left: Cell::default(),
            exit_write: RefCell::default(),
            fail_write_out: Cell::default(),
            write_outs: RefCell::default(),
            children: Cell::default(),
            kept: RefCell::default(),
            last_line: Cell::default(),
            prepared: RefCell::default(),
            conf: RefCell::default(),
            calls: RefCell::default(),
            bound_read_only: Cell::default(),
            mounted_anew: Cell::default(),
        }
    }
}

fn set(slots: &Cell<[bool; SLOT_COUNT]>, slot: usize, value: bool) {
    let mut now = slots.get();
    now[slot] = value;
    slots.set(now);
}

impl State {
    fn call(&self, call: String) {
        self.calls.borrow_mut().push(call);
    }

    fn called(&self, call: impl AsRef<str>) -> bool {
        self.calls.borrow().iter().any(|c| c == call.as_ref())
    }

    /// The calls since the last look.
    fn take_calls(&self) -> Vec<String> {
        self.calls.take()
    }

    fn written(&self) -> Vec<String> {
        let outs = self.write_outs.borrow();
        outs.iter().map(|(dev, _)| dev.clone()).collect()
    }

    fn start(&self, argv: [&str; 1], start: Start) -> Option<i32> {
        let pid = start(SpawnSpec::new(argv))?;
        self.children.set(self.children.get() + 1);
        Some(pid)
    }
}

struct FakeUsbIo(Rc<State>);

impl UsbIo for FakeUsbIo {
    fn udc_exists(&self, _: &Context, udc: &str) -> bool {
        self.0.udc_present.get() && udc == "fcc00000.usb"
    }
    fn prepare(
        &mut self,
        _: &Context,
        gadget: &Gadget,
        model: &[u8],
        serial: &str,
        debug: bool,
    ) -> Result<(), String> {
        let debug = if debug { " debug" } else { "" };
        *self.0.prepared.borrow_mut() = format!("{} {} {serial}{debug}", gadget.udc, text(model));
        match self.0.prepare_ok.get() {
            true => Ok(()),
            false => Err("configfs has no usb_gadget".into()),
        }
    }
    fn debug_link(&mut self, _: &Context, up: bool) {
        let to = if up { "up" } else { "down" };
        self.0.call(format!("debuglink {to}"));
    }
    fn adopt_debug_link(&mut self, _: &Context) -> bool {
        self.0.debug_link_left.get()
    }
    fn udc_state(&self, _: &Context, _: &str) -> Vec<u8> {
        self.0.udc.get().into()
    }
    fn extcon_state(&self, _: &Context) -> Vec<u8> {
        self.0.extcon.get().into()
    }
    fn unit_serial(&self, _: &Context) -> Vec<u8> {
        b"c3d9b8674f4b94f6".to_vec()
    }
    fn bind(&mut self, _: &Context, udc: &str) -> BindResult {
        self.0.call(format!("bind {udc}"));
        self.0.bind_result.get()
    }
    fn unbind(&mut self, _: &Context) {
        self.0.call("unbind".into());
    }
    fn bind_slot(&mut self, _: &Context, slot: usize, fill: &SlotFill) -> Result<(), String> {
        self.0.call(format!("bindslot {slot} {}", text(&fill.path)));
        set(&self.0.bound_read_only, slot, fill.read_only);
        set(&self.0.mounted_anew, slot, false);
        Ok(())
    }
    fn unbind_slot(&mut self, _: &Context, slot: usize) {
        self.0.call(format!("unbindslot {slot}"));
    }
    fn slot_is_current(&self, _: &Context, slot: usize, _: &[u8]) -> bool {
        !self.0.mounted_anew.get()[slot]
    }
    fn release_slot(&mut self, _: &Context, slot: usize) -> ReleaseResult {
        self.0.call(format!("release {slot}"));
        match self.0.busy_releases.get() {
            0 => self.0.release_result.get(),
            n => {
                self.0.busy_releases.set(n - 1);
                ReleaseResult::Busy
            }
        }
    }
    fn pause(&mut self, _: &Context, time: Ms) {
        self.0.paused.set(self.0.paused.get() + time);
    }
    fn write_out(&mut self, _: &Context, dev: &[u8], start: Start) -> Option<i32> {
        if self.0.fail_write_out.get() {
            return None;
        }
        let child = self.0.children.get();
        self.0.write_outs.borrow_mut().push((text(dev), child));
        self.0.start(["thimsy-write-out"], start)
    }
    fn start_responder(&mut self, _: &Context, conf: &[u8], start: Start) -> Option<i32> {
        *self.0.conf.borrow_mut() = text(conf);
        self.0.call("start".into());
        self.0.start(["umtprd"], start)
    }
    fn stop_responder(&mut self, _: &Context, pid: i32) {
        self.0.call(format!("stop {pid}"));
    }
    fn responder_last_line(&self, _: &Context) -> Vec<u8> {
        self.0.last_line.get().into()
    }
    fn send(&mut self, _: &Context, text: &str) -> SendResult {
        match self.0.send_again.get() {
            0 => {
                self.0.call(format!("send {text}"));
                SendResult::Ok
            }
            n => {
                self.0.send_again.set(n - 1);
                SendResult::Again
            }
        }
    }
    fn live_connection(&self, _: &Context, udc: &str) -> Option<i32> {
        self.0.live.get().filter(|_| udc == "fcc00000.usb")
    }
    fn watch_exit(&mut self, _: i32) -> Option<OwnedFd> {
        let (reader, writer) = io::pipe().ok()?;
        *self.0.exit_write.borrow_mut() = Some(writer);
        Some(reader.into())
    }
    fn read_kept(&self, _: &Context) -> Vec<u8> {
        self.0.kept.borrow().clone().into()
    }
    fn write_kept(&mut self, _: &Context, kept: &[u8]) {
        *self.0.kept.borrow_mut() = text(kept);
    }
    fn clear_leftover(&mut self, _: &Context) {
        self.0.call("leftover".into());
        self.0.kept.borrow_mut().clear();
    }
}

struct UsbRig {
    rig: Rig,
    io: Rc<State>,
    serial: Cell<u32>,
}

impl std::ops::Deref for UsbRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

impl UsbRig {
    /// Not started yet.
    fn on(device: &str) -> Self {
        let io = Rc::<State>::default();
        let module = Usb::new(Box::new(FakeUsbIo(Rc::clone(&io))));
        Self {
            rig: Rig::of(Box::new(module), device),
            io,
            serial: Cell::new(0),
        }
    }

    fn started() -> Self {
        let r = Self::on(ARC);
        r.start();
        r
    }

    /// On a board whose controller is not there yet (`udc` false: the port in host role, a late probe) or whose gadget
    /// cannot be made yet (`prepare` false).
    fn unsupported(udc: bool, prepare: bool) -> Self {
        let r = Self::on(ARC);
        r.io.udc_present.set(udc);
        r.io.prepare_ok.set(prepare);
        r.start();
        r.assert_supported(false);
        r
    }

    /// With a connection that a session before left, and its slots.
    fn adopting(volumes: &str, kept: &str, udc: &'static str, extcon: &'static str) -> Self {
        let r = Self::on(ARC);
        r.leave_connection(volumes, kept, udc, extcon);
        r.start();
        r
    }

    fn leave_connection(&self, volumes: &str, kept: &str, udc: &'static str, extcon: &'static str) {
        self.write_volumes(volumes);
        self.io.live.set(Some(4242));
        *self.io.kept.borrow_mut() = kept.into();
        self.io.udc.set(udc);
        self.io.extcon.set(extcon);
        self.set(FIRST_FRAME_KEY, "1");
    }

    fn assert_supported(&self, yes: bool) {
        let want = if yes { "1" } else { "0" };
        assert_eq!(self.value(SUPPORTED_KEY), want);
    }

    fn state(&self) -> String {
        self.value(STATE_KEY)
    }

    fn write_volumes(&self, list: &str) {
        let volumes = format!("{{\"version\":1,\"volumes\":[{list}]}}");
        self.write(VOLUMES_JSON, volumes);
    }

    fn volumes(&self, list: &str) {
        self.write_volumes(list);
        self.serial.set(self.serial.get() + 1);
        self.set_key(VOLUMES_SERIAL_KEY, &self.serial.get().to_string());
    }

    fn cable(&self, extcon: &'static str) {
        self.io.extcon.set(extcon);
        self.host.uevent(&uevent("change", "extcon", &[]));
    }

    /// The controller probes, in its device role.
    fn udc_added(&self) {
        self.host.uevent(&uevent("add", "udc", &[]));
    }

    /// Plugs a computer in after Nano's first frame, and brings the connection up to "connected".
    fn connect(&self) {
        self.set_key(FIRST_FRAME_KEY, "1");
        self.cable("USB=1\nSDP=1\n");
        self.advance(BIND_FIRST_MS);
        self.io.udc.set("configured");
        self.advance(POLL_MS);
        assert_eq!(self.state(), "connected");
    }

    /// How often umtprd was started.
    fn responders(&self) -> usize {
        let started = self.spawned_args(0);
        started.iter().filter(|name| *name == "umtprd").count()
    }

    fn release(&self, id: &str) -> Result<(), String> {
        self.host.release_drive(id.as_bytes())
    }

    /// The n-th write-out's child (0 first) ends.
    fn end_write_out(&self, n: usize, code: i32) {
        let (_, child) = self.io.write_outs.borrow()[n];
        assert!(self.finish(child, code));
    }

    fn key_file(&self, key: &str) -> u64 {
        let file = self.root().at(format!("/run/thimsy/props/{key}"));
        let about = std::fs::metadata(thimsy_base::path(&file));
        about.expect("the key's file").ino()
    }
}

fn vol(id: &str, kind: &str, boot: bool) -> String {
    format!(
        r#"{{"id":"{id}","state":"mounted","path":"/storage/{id}","kind":"{kind}","boot_disk":{boot}}}"#
    )
}

/// The same with its block device, as the session writes it.
fn vol_on(dev: &str, id: &str, kind: &str, boot: bool, read_only: bool) -> String {
    let vol = vol(id, kind, boot);
    let vol = vol.trim_end_matches('}');
    format!(r#"{vol},"dev":"{dev}","read_only":{read_only}}}"#)
}

const GAMES: &str = "/dev/mmcblk1p6";
const STICK: &str = "/dev/sda1";

fn games_vol() -> String {
    vol_on(GAMES, "9602-C755", "sd", true, false)
}

fn stick_vol() -> String {
    vol_on(STICK, "AAAA-0001", "usb", false, false)
}

fn game_card() -> String {
    vol("9602-C755", "sd", true)
}

fn usb_drive() -> String {
    vol("AAAA-0001", "usb", false)
}

#[test]
fn no_gadget_block_no_transfer() {
    let r = UsbRig::on("{}");
    r.start();
    assert!(r.running("Usb"));
    r.assert_supported(false);
    assert_eq!(r.state(), "");
    assert_eq!(r.ask("1:usb:transfer:on"), "error:unsupported");
    assert!(r.io.prepared.borrow().is_empty());
    assert!(r.logged("no usb.gadget block"));
}

#[test]
fn no_udc_or_no_configfs_no_transfer() {
    let r = UsbRig::unsupported(false, true);
    assert!(r.logged("no UDC fcc00000.usb"));
    let r = UsbRig::unsupported(true, false);
    assert!(r.logged("kmsg Usb: no file transfer: configfs has no usb_gadget"));
}

/// File Transfer's "supported" is not decided once (TODO.md U2): a UDC that probes late, or a gadget that cannot be
/// made at the start, is looked at again, on its uevent and on a timer, and the row appears without a session restart.
/// No gadget block in device.json stays final.
#[test]
fn a_late_udc_becomes_supported_on_its_uevent() {
    let r = UsbRig::unsupported(false, true);
    assert_eq!(r.ask("1:usb:transfer:on"), "error:unsupported");
    r.io.udc_present.set(true);
    r.udc_added();
    r.assert_supported(true);
    assert!(r.logged("file transfer is supported now"));
    assert_eq!(r.ask("2:usb:transfer:on"), "ok");
}

#[test]
fn a_late_udc_becomes_supported_on_the_retry_timer() {
    let r = UsbRig::unsupported(true, false); // configfs not ready at the start
    r.io.prepare_ok.set(true);
    r.advance(SUPPORTED_RETRY_MS - 1);
    r.assert_supported(false); // not yet: no busy retry
    r.advance(1);
    r.assert_supported(true);
}

// The other moments the decision is made again. None of these moves the clock, so the retry timer is not what makes
// them pass.

#[test]
fn a_late_udc_becomes_supported_on_nanos_request() {
    let r = UsbRig::unsupported(false, true);
    assert_eq!(r.ask("1:usb:transfer:on"), "error:unsupported");
    r.io.udc_present.set(true);
    assert_eq!(r.ask("2:usb:transfer:on"), "ok");
    r.assert_supported(true);
}

#[test]
fn a_late_udc_becomes_supported_on_nanos_first_frame() {
    let r = UsbRig::unsupported(false, true);
    r.io.udc_present.set(true);
    r.volumes(&game_card()); // not a moment of its own: it comes often at boot
    r.assert_supported(false);
    r.set_key(FIRST_FRAME_KEY, "1");
    r.assert_supported(true);
    // The frame also made the connection ready: a computer gets one, with the drive already read.
    r.cable("USB=1\nSDP=1\n");
    assert_eq!(r.responders(), 1);
    assert!(r.io.called("bindslot 0 /storage/9602-C755"));
}

/// CU-FIRST-BOOT-17: Nano never draws, and the cable still connects once the deferred services ran.
#[test]
fn the_cable_connects_without_a_first_frame() {
    let r = UsbRig::unsupported(false, true);
    r.io.udc_present.set(true);
    r.cable("USB=1\nSDP=1\n");
    r.set_key(DEFERRED_DONE_KEY, "0");
    assert_eq!(r.responders(), 0);
    r.set_key(DEFERRED_DONE_KEY, "1");
    r.assert_supported(true);
    assert_eq!(r.responders(), 1);
}

/// The first ARC-D: umtprd ended at once at each start, and the session's log said only "exited 1".
#[test]
fn a_responder_that_fails_says_why() {
    let r = UsbRig::started();
    r.set_key(FIRST_FRAME_KEY, "1");
    r.cable("USB=1\nSDP=1\n");
    assert_eq!(r.responders(), 1);
    r.io.last_line.set("mq_open error 22 (Invalid argument)");
    r.finish(0, 1);
    assert!(r.logged("exited 1: mq_open error 22 (Invalid argument)"));
}

#[test]
fn a_late_udc_becomes_supported_on_the_wake() {
    let r = UsbRig::unsupported(false, true);
    r.io.udc_present.set(true);
    r.sleep_steps(SleepPhase::PreSuspend);
    r.assert_supported(false);
    r.sleep_steps(SleepPhase::PostWake);
    r.assert_supported(true);
}

/// CU-GROUP-W40-2: the timer looks for a minute after the start or an event, then the module costs nothing until the
/// next event; a controller that comes later sends one.
#[test]
fn an_absent_udc_is_looked_for_a_minute_then_waited_for() {
    let r = UsbRig::unsupported(false, true);
    for i in 0..SUPPORTED_RETRIES {
        assert_ne!(r.host.next_deadline(), NEVER, "{i}");
        r.advance(SUPPORTED_RETRY_MS);
    }
    assert_eq!(r.host.next_deadline(), NEVER);
    r.io.udc_present.set(true);
    r.advance(SUPPORTED_RETRY_MS * 10);
    r.assert_supported(false);
    r.udc_added();
    r.assert_supported(true);
}

#[test]
fn an_event_opens_a_new_minute_of_looks() {
    let r = UsbRig::unsupported(true, false);
    r.advance(SUPPORTED_RETRY_MS);
    for _ in 0..SUPPORTED_RETRIES {
        r.advance(SUPPORTED_RETRY_MS);
    }
    assert_eq!(r.host.next_deadline(), NEVER);
    assert_eq!(r.ask("1:usb:transfer:on"), "error:unsupported");
    r.io.prepare_ok.set(true); // the gadget can be made a moment after the request: no uevent says so
    assert_ne!(r.host.next_deadline(), NEVER);
    r.advance(SUPPORTED_RETRY_MS);
    r.assert_supported(true);
}

/// A look that finds nothing new writes nothing: each write wakes every reader of the props folder.
#[test]
fn a_look_that_finds_nothing_new_writes_no_key() {
    let r = UsbRig::unsupported(false, true);
    let before = r.key_file(SUPPORTED_KEY);
    r.advance(SUPPORTED_RETRY_MS);
    assert_eq!(r.key_file(SUPPORTED_KEY), before); // a write is a new file renamed over the old one
}

/// USB Debugging turned on while there is no gadget: kept for when there is one, and the timer that looks for it stays
/// armed (run() would find no deadline and cancel it).
#[test]
fn usb_debugging_while_unsupported_keeps_the_looks() {
    let r = UsbRig::unsupported(false, true);
    r.set_key(DEBUG_KEY, "1");
    assert_eq!(r.value(DEBUG_STATE_KEY), "off");
    r.io.udc_present.set(true);
    r.advance(SUPPORTED_RETRY_MS);
    r.assert_supported(true);
    assert_eq!(r.value(DEBUG_STATE_KEY), "waiting");
}

#[test]
fn no_gadget_block_is_not_retried() {
    let r = UsbRig::on("{}");
    r.start();
    r.advance(SUPPORTED_RETRY_MS * 2);
    r.udc_added();
    r.assert_supported(false);
    assert!(r.io.prepared.borrow().is_empty());
}

#[test]
fn the_gadget_is_made_at_start_and_nothing_runs_until_nano_has_drawn() {
    let r = UsbRig::started();
    r.assert_supported(true);
    let serial = serial_for(b"c3d9b8674f4b94f6");
    let prepared = format!("fcc00000.usb Anbernic RG ARC-D {serial}");
    assert_eq!(*r.io.prepared.borrow(), prepared);
    assert!(r.io.called("leftover"));
    assert_eq!(r.state(), "unplugged");
    r.cable("USB=1\nSDP=1\n");
    assert_eq!(r.responders(), 0);
    assert_eq!(r.state(), "connecting");
    r.set_key(FIRST_FRAME_KEY, "1");
    assert_eq!(r.responders(), 1);
    assert_eq!(r.value(RESPONDER_KEY), r.pids()[0].to_string());
}

#[test]
fn a_computer_gets_the_drives_a_responder_and_a_bind() {
    let r = UsbRig::started();
    r.volumes(&[game_card(), vol("1234-ABCD", "sd", false)].join(","));
    r.connect();
    // The slots were bound before the responder started, and its config says which are filled.
    let want = [
        "bindslot 0 /storage/9602-C755",
        "bindslot 1 /storage/1234-ABCD",
        "start",
        "bind fcc00000.usb",
    ];
    assert_eq!(r.io.calls.borrow()[1..=want.len()], want);
    let conf = r.io.conf.borrow();
    assert!(conf.contains("\"Game card\" \"rw,removable\"\n"));
    assert!(conf.contains("\"SD card\" \"rw,removable\"\n"));
    assert!(conf.contains("\"SD card 2\" \"rw,removable,notmounted\"\n"));
    // The product is the device's name, Thimsy without one.
    assert!(conf.contains("product \"Thimsy\""));
    // Nothing to tell the responder: its config has it all.
    let calls = r.io.calls.borrow();
    assert!(!calls.iter().any(|c| c.contains("send")), "{calls:?}");
}

/// U1: a drive mounted read-only for nano (OA-29) is bound read-only and offered read-only, and taking ownership of it
/// during the connection binds it again writable.
#[test]
fn a_drive_read_only_for_nano_is_bound_and_offered_read_only() {
    let r = UsbRig::started();
    let foreign = |ownership: &str| {
        let drive = format!(
            r#"{{"id":"ext4-1","state":"mounted","path":"/storage/ext4-1","kind":"usb","boot_disk":false,"read_only":false,"ownership":"{ownership}"}}"#
        );
        [game_card(), drive].join(",")
    };
    r.volumes(&foreign("needs_decision"));
    r.connect();
    assert!(r.io.called("bindslot 5 /storage/ext4-1"));
    assert!(!r.io.bound_read_only.get()[0]);
    assert!(r.io.bound_read_only.get()[5]);
    let conf = r.io.conf.borrow();
    assert!(conf.contains("\"Game card\" \"rw,removable\"\n"));
    assert!(conf.contains("\"USB drive 1\" \"ro,removable\"\n"));

    r.io.take_calls();
    r.volumes(&foreign("nano"));
    assert!(r.io.called("bindslot 5 /storage/ext4-1"));
    assert!(!r.io.bound_read_only.get()[5]);
}

#[test]
fn the_system_name_is_what_the_computer_shows() {
    let r = UsbRig::started();
    r.set(SYSTEM_NAME_KEY, "Kris's ARC");
    r.connect();
    assert!(r.io.conf.borrow().contains("product \"Kris's ARC\""));
}

#[test]
fn a_busy_bind_is_retried() {
    let r = UsbRig::started();
    r.io.bind_result.set(BindResult::Busy);
    r.set_key(FIRST_FRAME_KEY, "1");
    r.cable("SDP=1\n");
    r.advance(BIND_FIRST_MS);
    r.advance(BIND_RETRY_MS);
    r.io.bind_result.set(BindResult::Ok);
    r.advance(BIND_RETRY_MS);
    let calls = r.io.calls.borrow();
    let binds = calls.iter().filter(|c| *c == "bind fcc00000.usb");
    assert_eq!(binds.count(), 3);
    assert_eq!(r.state(), "connecting");
}

#[test]
fn drives_that_come_and_go_while_connected() {
    let r = UsbRig::started();
    r.volumes(&game_card());
    r.connect();
    r.io.take_calls();
    r.volumes(&[game_card(), usb_drive()].join(","));
    let bound = ["bindslot 5 /storage/AAAA-0001", "send mount:USB drive 1"];
    assert_eq!(r.io.take_calls(), bound);
    r.volumes(&game_card());
    // The computer is told first, then the bind is detached.
    let gone = ["send unmount:USB drive 1", "unbindslot 5"];
    assert_eq!(r.io.take_calls(), gone);
}

const BOUND_AGAIN: [&str; 4] = [
    "send unmount:SD card",
    "unbindslot 1",
    "bindslot 1 /storage/1234-ABCD",
    "send mount:SD card",
];

/// A card pulled and put in again while the session was busy: volumes.json reads as before, but the slot shows the card
/// that was pulled, and what the computer copied to it was lost without an error.
#[test]
fn a_card_put_in_again_unseen_is_bound_again() {
    let r = UsbRig::started();
    let list = [game_card(), vol("1234-ABCD", "sd", false)].join(",");
    r.volumes(&list);
    r.connect();
    r.io.take_calls();
    r.volumes(&list);
    assert!(r.io.take_calls().is_empty()); // the same mounts: a copy goes on undisturbed
    set(&r.io.mounted_anew, 1, true);
    r.volumes(&list);
    assert_eq!(r.io.take_calls(), BOUND_AGAIN);
}

#[test]
fn a_full_queue_is_tried_again_at_the_next_look() {
    let r = UsbRig::started();
    r.connect();
    r.io.send_again.set(1);
    r.volumes(&usb_drive());
    assert!(!r.io.called("send mount:USB drive 1"));
    r.advance(POLL_MS);
    assert!(r.io.called("send mount:USB drive 1"));
}

#[test]
fn nothing_is_sent_until_the_udc_is_configured() {
    let r = UsbRig::started();
    r.set_key(FIRST_FRAME_KEY, "1");
    r.cable("SDP=1\n");
    r.advance(BIND_FIRST_MS); // bound, not configured yet
    r.volumes(&usb_drive());
    assert!(r.io.called("bindslot 5 /storage/AAAA-0001"));
    assert!(!r.io.called("send mount:USB drive 1"));
    r.io.udc.set("configured");
    r.advance(POLL_MS);
    assert!(r.io.called("send mount:USB drive 1"));
    assert_eq!(r.state(), "connected");
}

#[test]
fn unplug_ends_the_connection() {
    let r = UsbRig::started();
    r.volumes(&usb_drive());
    r.connect();
    let pid = r.pids()[0];
    r.io.take_calls();
    r.cable("USB=0\nSDP=0\n");
    let stop = format!("stop {pid}");
    assert_eq!(r.io.take_calls(), ["unbind", &stop, "unbindslot 5"]);
    assert_eq!(r.state(), "unplugged");
    assert_eq!(r.value(RESPONDER_KEY), "");
    assert_eq!(r.value(SERIAL_KEY), "1");
    r.finish(0, 143); // the SIGTERM'd responder is reaped: nothing more happens
    assert_eq!(r.state(), "unplugged");
    assert_eq!(r.responders(), 1);
    // A charger is not a computer.
    r.cable("USB=0\nDCP=1\n");
    assert_eq!(r.state(), "charger");
    assert_eq!(r.responders(), 1);
}

#[test]
fn a_responder_that_ends_is_started_again_after_a_back_off() {
    let r = UsbRig::started();
    r.connect();
    r.finish(0, 1);
    assert_eq!(r.state(), "failed:responder");
    assert_eq!(r.value(SERIAL_KEY), "1");
    r.advance(retry_delay(1));
    assert_eq!(r.responders(), 2);
    assert_eq!(r.state(), "connecting");
}

#[test]
fn transfer_on_tries_a_failure_again_now() {
    let r = UsbRig::started();
    r.connect();
    assert_eq!(r.ask("4:usb:transfer:on"), "ok"); // up: kept
    assert_eq!(r.responders(), 1);
    r.finish(0, 1);
    assert_eq!(r.ask("5:usb:transfer:on"), "ok");
    assert_eq!(r.responders(), 2);
    let unknown = "error:unknown request usb:transfer:off";
    assert_eq!(r.ask("6:usb:transfer:off"), unknown);
}

#[test]
fn sleep_ends_the_connection_and_wake_starts_a_fresh_one() {
    let r = UsbRig::started();
    r.connect();
    r.sleep_steps(SleepPhase::PreSuspend);
    assert_eq!(r.state(), "connecting"); // a computer is still on the cable, nothing runs
    assert_eq!(r.value(RESPONDER_KEY), "");
    assert!(r.io.called(format!("stop {}", r.pids()[0])));
    r.sleep_steps(SleepPhase::PostWake);
    assert_eq!(r.responders(), 2);
}

#[test]
fn the_sessions_stop_ends_the_connection() {
    let r = UsbRig::started();
    r.connect();
    r.host.stop();
    assert!(r.io.called("unbind"));
    assert!(r.io.called(format!("stop {}", r.pids()[0])));
}

#[test]
fn no_timer_while_unplugged() {
    let r = UsbRig::started();
    r.set_key(FIRST_FRAME_KEY, "1");
    assert_eq!(r.host.next_deadline(), NEVER);
    r.connect();
    assert_ne!(r.host.next_deadline(), NEVER); // the UDC's state, once a second
    r.cable("USB=0\n");
    assert_eq!(r.host.next_deadline(), NEVER);
}

// ---- Eject (W40-D8d) ------------------------------------------------------------------------------------------------

#[test]
fn an_eject_tells_the_computer_then_lets_the_slot_go() {
    let r = UsbRig::started();
    r.volumes(&usb_drive());
    r.connect();
    r.io.take_calls();
    assert_eq!(r.release("AAAA-0001"), Ok(()));
    let calls = ["send unmount:USB drive 1", "release 5"];
    assert_eq!(r.io.take_calls(), calls);
    // The eject's volumes.json (the drive ejected) changes nothing more.
    r.volumes("");
    assert!(r.io.take_calls().is_empty());
    assert_eq!(*r.io.kept.borrow(), "");
    // Another drive, or none in a slot, is none of this module's business.
    assert_eq!(r.release("9602-C755"), Ok(()));
    assert!(r.io.take_calls().is_empty());
}

#[test]
fn an_eject_while_a_file_is_copied_is_busy_and_the_computer_gets_the_drive_back() {
    let r = UsbRig::started();
    r.volumes(&usb_drive());
    r.connect();
    r.io.take_calls();
    r.io.busy_releases.set(1000);
    let busy = Err("busy: a computer is copying a file on it".into());
    assert_eq!(r.release("AAAA-0001"), busy);
    assert_eq!(r.io.paused.get(), RELEASE_WINDOW_MS);
    let calls = r.io.take_calls();
    assert!(calls.len() >= 3);
    assert_eq!(calls[0], "send unmount:USB drive 1");
    assert_eq!(calls[calls.len() - 1], "send mount:USB drive 1");
    assert!(!calls.contains(&"unbindslot 5".into()));
    let line = "5\t1\tsame\t0\tAAAA-0001\t/storage/AAAA-0001\n";
    assert!(r.io.kept.borrow().contains(line));
    // The file ends within the window: the eject goes on.
    r.io.paused.set(0);
    r.io.busy_releases.set(3);
    assert_eq!(r.release("AAAA-0001"), Ok(()));
    assert_eq!(r.io.paused.get(), 3 * RELEASE_RETRY_MS);
    assert!(!r.io.called("send mount:USB drive 1"));
}

#[test]
fn a_failed_eject_brings_the_drive_back_with_the_next_volumes_json() {
    let r = UsbRig::started();
    r.volumes(&usb_drive());
    r.connect();
    assert_eq!(r.release("AAAA-0001"), Ok(()));
    r.io.take_calls();
    r.volumes(&usb_drive()); // still mounted: the drive's own umount failed
    let back = ["bindslot 5 /storage/AAAA-0001", "send mount:USB drive 1"];
    assert_eq!(r.io.take_calls(), back);
}

#[test]
fn an_eject_with_no_computer_has_nothing_to_let_go() {
    let r = UsbRig::started();
    r.volumes(&usb_drive());
    r.set_key(FIRST_FRAME_KEY, "1");
    r.io.take_calls();
    assert_eq!(r.release("AAAA-0001"), Ok(()));
    assert!(r.io.take_calls().is_empty());
}

#[test]
fn a_slot_that_cannot_be_unmounted_refuses_the_eject() {
    let r = UsbRig::started();
    r.volumes(&usb_drive());
    r.connect();
    r.io.release_result.set(ReleaseResult::Error);
    let stuck = Err("its file transfer slot could not be detached".into());
    assert_eq!(r.release("AAAA-0001"), stuck);
    assert!(r.io.called("send mount:USB drive 1"));
}

// ---- What a session that restarts finds (W40-D8d) -------------------------------------------------------------------

#[test]
fn the_slots_are_kept_for_a_session_that_restarts() {
    let r = UsbRig::started();
    r.volumes(&[game_card(), usb_drive()].join(","));
    r.connect();
    assert_eq!(
        *r.io.kept.borrow(),
        "0\t1\tsame\t0\t9602-C755\t/storage/9602-C755\n\
         5\t1\tsame\t0\tAAAA-0001\t/storage/AAAA-0001\n"
    );
    r.cable("USB=0\n");
    assert_eq!(*r.io.kept.borrow(), "");
}

const KEPT_DRIVE: &str = "5\t1\tsame\t0\tAAAA-0001\t/storage/AAAA-0001\n";

#[test]
fn a_live_connection_is_adopted() {
    let list = [usb_drive(), vol("1234-ABCD", "sd", false)].join(",");
    let r = UsbRig::adopting(&list, KEPT_DRIVE, "configured", "USB=1\nSDP=1\n");
    r.assert_supported(true);
    assert_eq!(r.state(), "connected");
    assert_eq!(r.value(RESPONDER_KEY), "4242");
    assert!(r.io.prepared.borrow().is_empty()); // the gadget is bound: left as it is
    assert!(!r.io.called("leftover"));
    assert!(!r.io.called("start"));
    assert!(!r.io.called("bindslot 5 /storage/AAAA-0001"));
    // The card that came while no session ran is added as for any insert.
    assert!(r.io.called("bindslot 1 /storage/1234-ABCD"));
    assert!(r.io.called("send mount:SD card"));
    assert!(!r.io.called("send mount:USB drive 1"));
    assert_eq!(r.watched.borrow().len(), 1);
    assert!(r.logged("adopted umtprd 4242"));
    // Its end comes through the pidfd: a fresh connection after the back-off.
    let fd = r.watched.borrow().first().copied();
    r.host.fd_ready(fd.expect("the pidfd"));
    assert_eq!(r.state(), "failed:responder");
    assert!(r.watched.borrow().is_empty());
    assert!(r.io.called("unbindslot 5"));
    r.advance(retry_delay(1));
    assert_eq!(r.responders(), 1);
}

#[test]
fn an_adopted_connection_whose_drive_went_is_told_so() {
    let kept = format!("{KEPT_DRIVE}3\t0\tstale\t0\t-\t-\n");
    let r = UsbRig::adopting("", &kept, "configured", "SDP=1\n");
    assert!(r.io.called("send unmount:USB drive 1"));
    assert!(r.io.called("unbindslot 5"));
    assert!(r.io.called("send unmount:SD card 3"));
    assert_eq!(*r.io.kept.borrow(), "");
}

/// The card was pulled and put in again while no session ran: the kept slot names it, but its bind is of the card that
/// was pulled.
#[test]
fn an_adopted_connection_whose_card_was_put_in_again_is_bound_again() {
    let list = vol("1234-ABCD", "sd", false);
    let kept = "1\t1\tsame\t0\t1234-ABCD\t/storage/1234-ABCD\n";
    let r = UsbRig::adopting(&list, kept, "configured", "SDP=1\n");
    assert!(!r.io.called("unbindslot 1"));
    r.io.take_calls();
    set(&r.io.mounted_anew, 1, true); // the session has looked at the drives: the card has its new mount
    r.volumes(&list);
    assert_eq!(r.io.take_calls(), BOUND_AGAIN);
    assert_eq!(r.value(RESPONDER_KEY), "4242"); // the computer's connection stays
}

#[test]
fn an_adopted_connection_with_no_computer_ends() {
    let r = UsbRig::adopting("", "", "configured", "USB=0\n");
    assert!(r.io.called("unbind"));
    assert!(r.io.called("stop 4242"));
    assert_eq!(r.state(), "unplugged");
    assert!(r.watched.borrow().is_empty());
}

#[test]
fn no_live_connection_means_the_leftover_is_cleared() {
    let r = UsbRig::started();
    assert!(r.io.called("leftover"));
    assert!(!r.io.prepared.borrow().is_empty());
}

#[test]
fn a_device_that_reads_its_udc_binds_first_and_sees_the_computer_after() {
    let r = UsbRig::on(FROM_UDC);
    r.start();
    r.assert_supported(true);
    assert_eq!(r.state(), "unplugged");
    assert_eq!(r.responders(), 0);
    // Nothing is bound, so the UDC reads "not attached": the gadget must still come up.
    r.set_key(FIRST_FRAME_KEY, "1");
    assert_eq!(r.responders(), 1);
    r.advance(BIND_FIRST_MS);
    assert!(r.io.called("bind fcc00000.usb"));
    r.advance(5 * POLL_MS);
    assert_eq!(r.state(), "unplugged");
    assert!(!r.io.called("unbind"));
    r.io.udc.set("configured");
    r.advance(POLL_MS);
    assert_eq!(r.state(), "connected");
    // The computer goes: that connection ends, and a fresh one waits for the next.
    r.io.udc.set("not attached");
    r.advance(POLL_MS);
    assert!(r.io.called("unbind"));
    assert!(r.io.called(format!("stop {}", r.pids()[0])));
    assert_eq!(r.state(), "unplugged");
    r.advance(2 * POLL_MS);
    assert_eq!(r.responders(), 2);
    assert_eq!(r.state(), "unplugged");
}

/// USB Debugging (parity-14): the debug link (the NCM device's address and udhcpd) follows a configured gadget with NCM
/// linked and goes at unplug; sys.thimsy.usb.debug says where it is.
#[test]
fn the_debug_link_follows_a_configured_gadget() {
    let r = UsbRig::started();
    let state = || r.value(DEBUG_STATE_KEY);
    let with_debug = || r.io.prepared.borrow().contains(" debug");
    assert_eq!(state(), "off");
    r.set_key(DEBUG_KEY, "1");
    assert_eq!(state(), "waiting");
    assert!(!r.io.called("debuglink up"));
    r.connect();
    // The responder started on a gadget with NCM linked.
    assert!(with_debug());
    assert!(r.io.called("debuglink up"));
    assert_eq!(state(), "up");
    r.io.take_calls();
    r.cable("USB=0\nSDP=0\n");
    assert!(r.io.called("debuglink down"));
    assert_eq!(state(), "waiting");
    // Off: no link, whatever the cable does.
    r.set_key(DEBUG_KEY, "0");
    assert_eq!(state(), "off");
    r.io.take_calls();
    r.connect();
    assert!(!r.io.called("debuglink up"));
    assert!(!with_debug());
}

/// The gadget's shape changes with USB Debugging, so a connection that is up ends and a new one starts on the new
/// gadget (unbind, stop, prepare, start, bind), as a responder restart does.
#[test]
fn toggling_usb_debugging_while_connected_starts_a_fresh_connection() {
    let r = UsbRig::started();
    r.connect();
    let first = r.pids()[0];
    assert!(!r.io.prepared.borrow().contains(" debug"));
    r.io.take_calls();
    r.set_key(DEBUG_KEY, "1");
    assert!(r.io.called("unbind"));
    assert!(r.io.called(format!("stop {first}")));
    assert!(r.responders() >= 2);
    assert!(r.io.prepared.borrow().contains(" debug"));
    r.advance(BIND_FIRST_MS);
    r.advance(POLL_MS);
    assert_eq!(r.state(), "connected");
    assert!(r.io.called("debuglink up"));
    assert_eq!(r.value(DEBUG_STATE_KEY), "up");
}

/// The restart is one step on a unit with extcon: the old connection's binds go before the new ones are made. A bind
/// over a bind left the first one after an eject, and the card stayed mounted.
#[test]
fn toggling_usb_debugging_binds_each_drive_once() {
    let r = UsbRig::started();
    r.volumes(&usb_drive());
    r.connect();
    let stop = format!("stop {}", r.pids()[0]);
    r.io.take_calls();
    r.set_key(DEBUG_KEY, "1");
    let want = [
        "unbind",
        &stop,
        "unbindslot 5",
        "bindslot 5 /storage/AAAA-0001",
        "start",
    ];
    assert_eq!(r.io.take_calls(), want);
}

/// A session that starts again takes over the debug link with the connection: no second udhcpd while USB Debugging is
/// on, and the link goes when it was turned off meanwhile.
#[test]
fn the_debug_link_is_adopted_with_its_connection() {
    let adopting = |left: bool, debugging: bool| {
        let r = UsbRig::on(ARC);
        r.leave_connection("", "", "configured", "USB=1\nSDP=1\n");
        r.io.debug_link_left.set(left);
        if debugging {
            r.set(DEBUG_KEY, "1");
        }
        r.start();
        r
    };
    let on = adopting(true, true);
    assert!(!on.io.called("debuglink up"));
    assert!(!on.io.called("debuglink down"));
    assert_eq!(on.value(DEBUG_STATE_KEY), "up");

    let off = adopting(true, false);
    assert!(off.io.called("debuglink down"));
    assert_eq!(off.value(DEBUG_STATE_KEY), "off");

    // None was left (the crash came before it): brought up as for a new connection.
    let none = adopting(false, true);
    assert!(none.io.called("debuglink up"));
}

/// Nano's keys are written when they change, not at each look at the UDC (once a second while a connection is up): each
/// write wakes the session itself and every program that watches the folder.
#[test]
fn a_connection_that_stays_as_it_is_writes_no_key() {
    let r = UsbRig::started();
    r.connect();
    for key in [STATE_KEY, RESPONDER_KEY, DEBUG_STATE_KEY] {
        let before = r.key_file(key);
        r.advance(POLL_MS);
        assert_eq!(r.key_file(key), before, "{key}"); // a write is a new file renamed over the old one
    }
}

/// umtprd cannot be started (no memory for a child, /run full): nothing runs, so the drives are let go and an eject
/// meets no bind, and it is tried again after the back-off.
#[test]
fn a_responder_that_cannot_start_lets_the_drives_go_and_is_tried_again() {
    let r = UsbRig::started();
    r.volumes(&usb_drive());
    r.set_key(FIRST_FRAME_KEY, "1");
    r.fail_spawn.set(true);
    r.cable("SDP=1\n");
    assert_eq!(r.state(), "failed:start");
    assert_eq!(r.value(RESPONDER_KEY), "");
    let last = r.io.calls.borrow().last().cloned();
    assert_eq!(last.as_deref(), Some("unbindslot 5"));
    r.fail_spawn.set(false);
    r.advance(retry_delay(1));
    assert_eq!(r.responders(), 1);
    assert_eq!(r.state(), "connecting");
}

// ---- Writing out what a computer copied -----------------------------------------------------------------------------

/// The computer says a copy is done while its last files are still in memory: a card pulled soon after the cable came
/// out lost them.
#[test]
fn unplug_writes_out_the_drives_the_computer_could_write_to() {
    let r = UsbRig::started();
    let read_only = vol_on("/dev/sdb1", "BBBB-0002", "usb", false, true);
    r.volumes(&[games_vol(), stick_vol(), read_only].join(","));
    r.connect();
    r.advance(5 * POLL_MS);
    assert!(r.io.written().is_empty()); // the copy goes on: nothing forced
    r.cable("USB=0\n");
    assert_eq!(r.io.written(), [GAMES, STICK]); // not the read-only one
    assert_eq!(r.state(), "unplugged"); // published without waiting for them
    assert_eq!(r.io.paused.get(), 0);
    r.end_write_out(0, 0);
    r.end_write_out(1, 0);
    assert_eq!(r.io.written().len(), 2);
    r.cable("USB=0\nDCP=1\n"); // a charger after it: no computer has gone
    assert_eq!(r.io.written().len(), 2);
}

/// Twelve USB drives: the last found no slot, so no computer saw it.
#[test]
fn a_drive_with_no_slot_is_not_written_out() {
    let r = UsbRig::started();
    let drive = |c| {
        vol_on(
            &format!("/dev/sd{c}1"),
            &format!("D-{c}"),
            "usb",
            false,
            false,
        )
    };
    let drives: Vec<_> = ('a'..'m').map(drive).collect();
    r.volumes(&drives.join(","));
    r.connect();
    r.cable("USB=0\n");
    let written = r.io.written();
    assert_eq!(written.len(), 11);
    assert_eq!(written[10], "/dev/sdk1");
}

#[test]
fn a_cable_no_computer_answered_on_writes_nothing_out() {
    let r = UsbRig::started();
    r.volumes(&games_vol());
    r.set_key(FIRST_FRAME_KEY, "1");
    r.cable("SDP=1\n");
    r.advance(BIND_FIRST_MS); // bound, never configured
    r.cable("USB=0\n");
    assert!(r.io.called("unbind"));
    assert!(r.io.written().is_empty());
}

/// The computer was turned off or put to sleep with the cable left in: the copy is over all the same.
#[test]
fn a_computer_that_stops_with_the_cable_in_is_written_out_once() {
    let r = UsbRig::started();
    r.volumes(&games_vol());
    r.connect();
    r.io.udc.set("suspended");
    r.advance(POLL_MS);
    assert_eq!(r.io.written(), [GAMES]);
    r.end_write_out(0, 0);
    r.advance(POLL_MS);
    r.cable("USB=0\n"); // nothing copied since
    assert_eq!(r.io.written().len(), 1);
}

#[test]
fn a_responder_that_ends_has_the_drives_written_out() {
    let r = UsbRig::started();
    r.volumes(&games_vol());
    r.connect();
    r.finish(0, 1);
    assert_eq!(r.state(), "failed:responder");
    assert_eq!(r.io.written(), [GAMES]);
}

#[test]
fn toggling_usb_debugging_writes_out_what_was_copied() {
    let r = UsbRig::started();
    r.volumes(&games_vol());
    r.connect();
    r.set_key(DEBUG_KEY, "1");
    assert_eq!(r.io.written(), [GAMES]);
    assert_eq!(r.responders(), 2); // the fresh connection did not wait for it
}

#[test]
fn a_device_that_reads_its_udc_writes_out_when_the_computer_goes() {
    let r = UsbRig::on(FROM_UDC);
    r.start();
    r.volumes(&games_vol());
    r.set_key(FIRST_FRAME_KEY, "1");
    r.advance(BIND_FIRST_MS);
    r.advance(POLL_MS);
    assert!(r.io.written().is_empty());
    r.io.udc.set("configured");
    r.advance(POLL_MS);
    r.io.udc.set("not attached");
    r.advance(POLL_MS);
    assert_eq!(r.io.written(), [GAMES]);
}

/// Plugged in again, more copied, and out again while the slow card still takes the first files: one child at a time,
/// and once more after it, as the first may have passed the new files.
#[test]
fn a_second_unplug_during_a_write_out_writes_once_more_after_it() {
    let r = UsbRig::started();
    r.volumes(&[games_vol(), stick_vol()].join(","));
    r.connect();
    r.cable("USB=0\n");
    assert_eq!(r.io.written(), [GAMES, STICK]);
    r.end_write_out(1, 0); // the stick is done, the card is not
    for _ in 0..2 {
        r.io.udc.set("not attached");
        r.connect();
        r.cable("USB=0\n");
    }
    // The stick does not wait for the card.
    assert_eq!(r.io.written(), [GAMES, STICK, STICK]);
    r.end_write_out(0, 0);
    assert_eq!(r.io.written(), [GAMES, STICK, STICK, GAMES]);
    r.end_write_out(3, 0);
    assert_eq!(r.io.written().len(), 4);
}

#[test]
fn a_drive_pulled_during_its_write_out_is_left_alone() {
    let r = UsbRig::started();
    r.volumes(&stick_vol());
    r.connect();
    r.cable("USB=0\n");
    r.connect();
    r.cable("USB=0\n"); // once more is due
    r.volumes(""); // pulled
    r.end_write_out(0, 1);
    assert_eq!(r.io.written().len(), 1);
    assert!(r.logged("/dev/sda1 was not written out"));
}

#[test]
fn an_eject_during_a_write_out_is_not_held_up() {
    let r = UsbRig::started();
    r.volumes(&stick_vol());
    r.connect();
    r.cable("USB=0\n");
    assert_eq!(r.io.written().len(), 1);
    r.io.take_calls();
    assert_eq!(r.release("AAAA-0001"), Ok(()));
    assert!(r.io.take_calls().is_empty());
    assert_eq!(r.io.paused.get(), 0);
}

/// The drive's own umount has written it.
#[test]
fn an_ejected_drive_is_not_written_out_at_the_unplug() {
    let r = UsbRig::started();
    r.volumes(&[games_vol(), stick_vol()].join(","));
    r.connect();
    assert_eq!(r.release("AAAA-0001"), Ok(()));
    r.volumes(&games_vol());
    r.cable("USB=0\n");
    assert_eq!(r.io.written(), [GAMES]);
}

/// The sleep's sync comes right after the step, and rcK writes everything at a power-off.
#[test]
fn a_sleep_and_the_sessions_stop_start_no_write_out() {
    let r = UsbRig::started();
    r.volumes(&games_vol());
    r.connect();
    r.sleep_steps(SleepPhase::PreSuspend);
    assert!(r.io.called("unbind"));
    assert!(r.io.written().is_empty());
    r.sleep_steps(SleepPhase::PostWake);
    r.advance(BIND_FIRST_MS);
    r.advance(POLL_MS);
    assert_eq!(r.state(), "connected");
    r.host.stop();
    assert!(r.io.written().is_empty());
}

#[test]
fn a_write_out_that_cannot_start_is_tried_at_the_next_unplug() {
    let r = UsbRig::started();
    r.volumes(&games_vol());
    r.connect();
    r.io.fail_write_out.set(true);
    r.cable("USB=0\n");
    assert!(r.io.written().is_empty());
    r.io.fail_write_out.set(false);
    r.connect();
    r.cable("USB=0\n");
    assert_eq!(r.io.written(), [GAMES]);
}

/// The session was started again during a copy, and the cable came out before it looked.
#[test]
fn an_adopted_connection_that_is_over_is_written_out() {
    let kept = "0\t1\tsame\t0\t9602-C755\t/storage/9602-C755\n";
    let r = UsbRig::adopting(&games_vol(), kept, "not attached", "USB=0\n");
    assert!(r.io.called("stop 4242"));
    assert_eq!(r.io.written(), [GAMES]);
}
