// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Usb module: USB file transfer on Linux (MTP-A; mtp_plan.md stage M4; W40-D8c; linux/docs/session.md "Usb";
//! DECISIONS.md CU-W40-D8-3). The handheld is the USB device and uMTP-Responder (umtprd) answers the computer; the
//! session owns the gadget and the responder, since Nano may not write configfs (OA-27). core/usb_gadget.rs has the
//! rules, io/usb.rs the system calls.
//!
//!   - Supported (sys.thimsy.usb.supported=1, which shows Nano's File Transfer row through Cap::Mtp) when device.json
//!     has a usable usb.gadget block, its UDC exists and the gadget, FunctionFS and the slots' folder could be made. A
//!     block device.json does not give is final; a UDC that is not there yet (the port in host role at boot, a
//!     controller probing late) or a gadget that could not be made yet is looked at again on a udc/extcon uevent, on
//!     Nano's first frame, on the wake and on Nano's usb:transfer:on, and every SUPPORTED_RETRY_MS for
//!     SUPPORTED_RETRIES looks after the start and after each of those (CU-GROUP-W40-2), so File Transfer appears when
//!     the hardware does, without a session restart. Until then 0, with the reason in the log (once per reason), and
//!     nothing else happens.
//!   - Always on, as nano-144 (CU-W40-D8-2): after Nano's first frame (sys.thimsy.nano.first_frame, latched), a
//!     computer on the cable (an extcon uevent, or the UDC's state for cable "udc") gets a connection: the slots'
//!     drives bound, umtprd.conf rendered, umtprd started, the UDC bound (core/usb_gadget.rs). Unplug, a charger, sleep
//!     (a step before the sync) or the session's stop end it: unbind, SIGTERM, the binds detached,
//!     sys.thimsy.usb.serial bumped.
//!   - What a computer copied is written out when it goes: once the UDC no longer reads "configured" (cable out, the
//!     gadget unbound, umtprd's end, the computer off or asleep with the cable in), each writable drive in a slot gets
//!     a child that writes it out (UsbIo::write_out), so a card pulled soon after holds the last files. The session
//!     never waits for it. One child a drive at a time; a computer that goes again meanwhile has the drive written once
//!     more after it. Not at a sleep (its own sync comes right after) nor at the session's stop (rcK writes
//!     everything).
//!   - Nano's request usb:transfer:on (the File Transfer row): "ok", keeping a connection that is up and trying a
//!     failed one again now; "error:unsupported" where the gadget is not.
//!   - The drives: at each sys.thimsy.volumes.serial the module reads volumes.json and moves the slot table
//!     (core/usb_gadget.rs SlotTable). While a connection runs, a drive that went is unmounted on the computer
//!     ("unmount:<slot name>", once the UDC is configured) and its bind detached; a new one is bound and mounted
//!     ("mount:<slot name>"). A message the queue refuses (EAGAIN) is sent again at the next look at the UDC (every
//!     second while a connection runs).
//!   - Publishes sys.thimsy.usb.state, sys.thimsy.usb.responder (umtprd's pid while it runs for a connection; Nano's
//!     transfer watch, OA-81, reads its byte count) and sys.thimsy.usb.serial.
//!
//! Nothing per frame: a timer only while a connection is up or coming up (the UDC's state, once a second), during a
//! bind's retries and a back-off, always once a second for cable "udc", or for the first minute of looks for a gadget
//! that is not there yet (SUPPORTED_RETRIES).

use std::collections::BTreeMap;
use std::os::fd::{AsRawFd, OwnedFd, RawFd};

use thimsy_base::boot_marks::DEFERRED_DONE_KEY;
use thimsy_base::uevent::Uevent;
use thimsy_base::{json, show};

use crate::core::Ms;
use crate::core::module::{
    Answer, Context, Declarations, Module, Request, SleepPhase, ok, rank, refuse,
};
use crate::core::usb_gadget::*;
use crate::io::proc::exit_code;
use crate::io::sysfs::parse_int;
use crate::io::usb::{ReleaseResult, SendResult, SystemUsbIo, UsbIo};

/// After the radios, before the sync
pub const SLEEP_RANK: i32 = rank::SYNC - 50;
pub const WAKE_RANK: i32 = rank::WAKE_WIFI + 60;

const STEP_OFF: &str = "end-connection";
const STEP_ON: &str = "read-cable";
const TICK: i32 = 1;
/// The adopted umtprd's pidfd
const ADOPTED_EXIT: i32 = 1;

pub struct Usb {
    io: Box<dyn UsbIo>,
    /// None while the gadget is not usable
    gadget: Option<Gadget>,
    connection: Connection,
    table: SlotTable,
    sync: SlotSync,
    /// The filling bound on each slot's folder (0: none)
    bound: Generations,
    /// The responder this module started (or adopted) last
    responder: Option<i32>,
    /// volumes.json's mounted drives, as last read
    drives: Vec<Drive>,
    /// A computer has the drives, not written out since
    shown: bool,
    /// Devices being written out; true: once more after
    writing: BTreeMap<Vec<u8>, bool>,
    /// The adopted responder's pidfd
    exit_fd: Option<OwnedFd>,
    /// What write_kept wrote last
    kept: Vec<u8>,
    /// USB Debugging (persist.thimsy.usb.debug)
    debug: bool,
    /// usb0 and udhcpd are up
    debug_link: bool,
    no_extcon_logged: bool,
    /// The timer's looks left in this window (SUPPORTED_RETRIES)
    retries_left: u32,
    /// The last reason logged, so a retry does not repeat it
    unsupported_why: Option<String>,
}

pub fn make() -> Box<dyn Module> {
    Box::new(Usb::new(Box::new(SystemUsbIo::default())))
}

/// Why the gadget is not usable now.
struct Unsupported {
    why: String,
    /// It can change: no UDC yet, a gadget that could not be made
    can_change: bool,
}

impl Usb {
    pub fn new(io: Box<dyn UsbIo>) -> Self {
        Self {
            io,
            gadget: None,
            connection: Connection::new(false, false),
            table: SlotTable::default(),
            sync: SlotSync::default(),
            bound: Generations::default(),
            responder: None,
            drives: Vec::new(),
            shown: false,
            writing: BTreeMap::new(),
            exit_fd: None,
            kept: Vec::new(),
            debug: false,
            debug_link: false,
            no_extcon_logged: false,
            retries_left: 0,
            unsupported_why: None,
        }
    }

    /// The supported decision (above), made at the start, and made again while the reason it failed can change under a
    /// running session: a port in host role at boot, a controller that probes later, configfs not ready. device.json's
    /// block cannot change, so its absence is final. True when the gadget is usable now. `event`: something happened
    /// that can change the answer (the start, a uevent, Nano's first frame, the wake, a request), which opens a new
    /// window of SUPPORTED_RETRIES timer looks; the timer's own looks do not, so a gadget that never comes costs
    /// nothing after the window.
    fn ensure_supported(&mut self, ctx: &Context, event: bool) -> bool {
        if self.connection.supported() {
            return true;
        }
        if event {
            self.retries_left = SUPPORTED_RETRIES;
        }
        self.debug = ctx.is_on(DEBUG_KEY);
        let found = self.find_gadget(ctx);
        ctx.publish(SUPPORTED_KEY, if found.is_ok() { "1" } else { "0" });
        let (gadget, live) = match found {
            Ok(found) => found,
            Err(Unsupported { why, can_change }) => {
                if self.unsupported_why.as_ref() != Some(&why) {
                    ctx.log(format!("no file transfer: {why}"));
                }
                self.unsupported_why = Some(why);
                ctx.publish(STATE_KEY, "");
                ctx.publish(RESPONDER_KEY, "");
                if can_change && self.retries_left > 0 {
                    self.retries_left -= 1;
                    ctx.set_timer_in(TICK, SUPPORTED_RETRY_MS);
                }
                return false;
            }
        };
        self.connection = Connection::new(true, gadget.cable == CableSource::Udc);
        if self.unsupported_why.take().is_some() {
            ctx.log(format!("file transfer is supported now ({})", gadget.udc));
        }
        self.gadget = Some(gadget);
        if let Some(pid) = live {
            self.adopt(ctx, pid);
        }
        self.read_drives(ctx);
        self.read_cable(ctx);
        // A session that starts again after Nano's first frame does not wait for another. The deferred services also
        // run when Nano never draws (core/supervisor.rs), and then the cable is the way in to find out why, so their
        // end counts as well (CU-FIRST-BOOT-17).
        if ctx.is_on(FIRST_FRAME_KEY) || ctx.is_on(DEFERRED_DONE_KEY) {
            self.connection.set_ready(ctx.now());
        }
        self.run(ctx);
        true
    }

    /// The gadget, ready to be bound, and the umtprd of a connection that a session before left whole, which is taken
    /// over; anything less is cleared.
    fn find_gadget(&mut self, ctx: &Context) -> Result<(Gadget, Option<i32>), Unsupported> {
        let gadget = gadget_from(ctx.device()).map_err(|why| Unsupported {
            why,
            can_change: false,
        })?;
        let not_yet = |why| Unsupported {
            why,
            can_change: true,
        };
        if !self.io.udc_exists(ctx, &gadget.udc) {
            return Err(not_yet(format!("no UDC {}", gadget.udc)));
        }
        let live = self.io.live_connection(ctx, &gadget.udc);
        if live.is_none() {
            self.io.clear_leftover(ctx);
            if let Err(why) = self.prepare(ctx, &gadget) {
                if self.unsupported_why.as_ref() != Some(&why) {
                    ctx.kmsg(format!("no file transfer: {why}"));
                }
                return Err(not_yet(why));
            }
        }
        Ok((gadget, live))
    }

    fn prepare(&mut self, ctx: &Context, gadget: &Gadget) -> Result<(), String> {
        let model = conf_string(ctx.device()["model"].as_bytes().unwrap_or_default());
        let serial = serial_for(&self.io.unit_serial(ctx));
        self.io.prepare(ctx, gadget, &model, &serial, self.debug)
    }

    fn udc(&self) -> &str {
        self.gadget.as_ref().map_or("", |g| &g.udc)
    }

    fn cable_from_udc(&self) -> bool {
        let cable = self.gadget.as_ref().map(|g| g.cable);
        cable == Some(CableSource::Udc)
    }

    fn adopt(&mut self, ctx: &Context, pid: i32) {
        // The slots as the last session kept them; volumes.json is read right after and changes them as for any change
        // (unmount: and detach for a drive that went, bind and mount: for a new one).
        let mut have = Generations::default();
        self.kept = self.io.read_kept(ctx); // so the first change writes the file again
        for k in parse_kept(&self.kept) {
            if k.bound {
                self.bound[k.slot] = self.table.seed(k.slot, &k.id, &k.path, k.read_only);
            }
            have[k.slot] = match k.shown {
                Shown::Same => self.bound[k.slot],
                Shown::Stale => SlotSync::STALE,
                Shown::None => 0,
            };
        }
        self.sync = SlotSync {
            have,
            want: self.bound,
        };
        self.connection.adopt(pid, ctx.now());
        self.shown = true; // that session's computer may have gone since
        self.read_udc_state(ctx);
        // The debug link of that session too: run() keeps it, or ends it when USB Debugging went off.
        self.debug_link = self.io.adopt_debug_link(ctx);
        self.responder = Some(pid);
        let fd = self.io.watch_exit(pid);
        self.exit_fd = fd.filter(|fd| ctx.watch_fd(fd.as_raw_fd(), ADOPTED_EXIT, false));
        if self.exit_fd.is_none() {
            ctx.log("cannot watch the adopted umtprd's end");
        }
        ctx.log(format!("adopted umtprd {pid} and its connection"));
    }

    fn close_exit_fd(&mut self, ctx: &Context) {
        if let Some(fd) = self.exit_fd.take() {
            ctx.unwatch_fd(fd.as_raw_fd());
        }
    }

    fn responder_ended(&mut self, ctx: &Context, pid: i32, how: &str) {
        ctx.log(format!("umtprd {pid} {how}"));
        if self.responder == Some(pid) {
            self.responder = None;
        }
        self.connection.exited(pid, ctx.now());
        self.run(ctx);
    }

    fn read_udc_state(&mut self, ctx: &Context) {
        let state = self.io.udc_state(ctx, self.udc());
        self.connection.set_udc_state(&state);
    }

    fn read_cable(&mut self, ctx: &Context) {
        let cable = if self.cable_from_udc() {
            udc_cable(&self.io.udc_state(ctx, self.udc()))
        } else {
            let cable = extcon_cable(&self.io.extcon_state(ctx));
            if cable.is_none() && !self.no_extcon_logged {
                ctx.log(
                    "no USB extcon: a computer is never seen (device.json usb.gadget.cable)",
                );
                self.no_extcon_logged = true;
            }
            cable.unwrap_or(Cable::None)
        };
        if cable != self.connection.cable() {
            ctx.log(format!("cable {}", cable.name()));
        }
        self.connection.set_cable(cable, ctx.now());
    }

    fn read_drives(&mut self, ctx: &Context) {
        let text = ctx.sysfs().read_all(VOLUMES_JSON);
        let volumes = text.and_then(|text| json::parse(&text, Default::default()).ok());
        if let Some(volumes) = volumes {
            self.drives = mounted_drives(&volumes);
            self.apply_drives(ctx);
        }
    }

    fn apply_drives(&mut self, ctx: &Context) {
        // A card pulled and put in again before this module looked (the session was busy, or was started again
        // meanwhile) reads the same in volumes.json, but its slot still shows the filesystem of the card that was
        // pulled: what a computer copied there would be lost without an error.
        let current = |slot, fill: &SlotFill| self.io.slot_is_current(ctx, slot, &fill.path);
        let replaced: [bool; SLOT_COUNT] = std::array::from_fn(|slot| {
            let fill = self.table.at(slot).filter(|_| self.bound[slot] != 0);
            fill.is_some_and(|fill| !current(slot, fill))
        });
        let (changes, unplaced) = self.table.update(&self.drives, &replaced);
        for id in unplaced {
            let id = show(&id);
            ctx.log(format!(
                "drive {id} is not offered: every slot of its kind is full"
            ));
        }
        for c in changes.iter().filter(|c| replaced[c.slot]) {
            if let (Some(before), Some(after)) = (&c.before, &c.after)
                && before.id == after.id
            {
                ctx.log(format!("drive {} was put in again", show(&after.id)));
            }
        }
        if self.responder.is_none() {
            return; // no connection: the next one binds from the table
        }
        // Emptyings first: the computer is told, then the bind is detached (lazily: the drive may be gone).
        for c in &changes {
            if c.before.is_none() || self.bound[c.slot] == 0 {
                continue;
            }
            self.set_bound(ctx, c.slot, 0);
            self.io.unbind_slot(ctx, c.slot);
        }
        for c in &changes {
            if let Some(after) = &c.after {
                match self.io.bind_slot(ctx, c.slot, after) {
                    Ok(()) => self.bound[c.slot] = after.generation,
                    Err(why) => ctx.log(why),
                }
            }
        }
        self.sync.want = self.bound;
    }

    /// What is bound on a slot's folder now, which a computer that is there is told.
    fn set_bound(&mut self, ctx: &Context, slot: usize, generation: u64) {
        self.bound[slot] = generation;
        self.sync.want = self.bound;
        if self.connection.configured() {
            self.flush(ctx);
        }
    }

    fn start_responder(&mut self, ctx: &Context) {
        // The gadget as the plan now says (USB Debugging may have toggled since start).
        if let Some(gadget) = self.gadget.clone()
            && let Err(why) = self.prepare(ctx, &gadget)
        {
            ctx.log(format!("gadget prepare: {why}"));
        }
        // USB Debugging's restart stops the old responder and starts this one in one go, so the old connection's binds
        // are still there. A second bind over one would leave the first in place when the slot is let go: an ejected
        // card would stay mounted.
        self.detach_all(ctx);
        let (mut filled, mut read_only) = ([false; SLOT_COUNT], [false; SLOT_COUNT]);
        for slot in 0..SLOT_COUNT {
            let Some(fill) = self.table.at(slot) else {
                continue;
            };
            match self.io.bind_slot(ctx, slot, fill) {
                Ok(()) => {
                    self.bound[slot] = fill.generation;
                    (filled[slot], read_only[slot]) = (true, fill.read_only);
                }
                Err(why) => ctx.log(why),
            }
        }
        self.sync = SlotSync::new(&self.bound);
        let info = ConfInfo {
            product: ctx.value(SYSTEM_NAME_KEY),
            serial: serial_for(&self.io.unit_serial(ctx)),
            version: ctx.value(BUILD_VERSION_KEY),
        };
        let start = |spec| {
            ctx.spawn_then::<Self>(spec, |me, ctx, pid, status| {
                let code = exit_code(status);
                let mut how = format!("exited {code}");
                // What it failed on is only in its own log.
                if code > 0 {
                    let why = me.io.responder_last_line(ctx);
                    if !why.is_empty() {
                        how += &format!(": {}", show(&why));
                    }
                }
                me.responder_ended(ctx, pid, &how);
            })
        };
        let conf = render_conf(&info, &filled, &read_only);
        self.responder = self.io.start_responder(ctx, &conf, &start);
        if let Some(pid) = self.responder {
            ctx.log(format!("umtprd {pid} started"));
        }
        self.connection.started(self.responder, ctx.now());
    }

    fn detach_all(&mut self, ctx: &Context) {
        for slot in 0..SLOT_COUNT {
            if std::mem::take(&mut self.bound[slot]) != 0 {
                self.io.unbind_slot(ctx, slot);
            }
        }
    }

    /// The drives a computer could write to, each in a child of its own: a drive that stopped answering does not keep
    /// the others waiting.
    fn write_out_drives(&mut self, ctx: &Context) {
        let offered = |d: &&Drive| {
            !d.read_only && !d.dev.is_empty() && self.table.slot_of(&d.id).is_some()
        };
        let devices: Vec<_> = self.drives.iter().filter(offered).collect();
        let devices: Vec<_> = devices.into_iter().map(|d| d.dev.clone()).collect();
        for dev in devices {
            match self.writing.get_mut(&dev) {
                Some(again) => *again = true, // it may have passed what was copied since it started
                None => self.write_out(ctx, dev),
            }
        }
    }

    fn write_out(&mut self, ctx: &Context, dev: Vec<u8>) {
        let start = |spec| {
            let dev = dev.clone();
            ctx.spawn_then::<Self>(spec, move |me, ctx, _, status| {
                let again = me.writing.remove(&dev) == Some(true);
                let code = exit_code(status);
                if code != 0 {
                    ctx.log(format!("{} was not written out (exit {code})", show(&dev)));
                }
                if again && me.drives.iter().any(|d| d.dev == dev) {
                    me.write_out(ctx, dev);
                }
            })
        };
        // One that cannot start: the kernel writes it by itself, later.
        if self.io.write_out(ctx, &dev, &start).is_some() {
            self.writing.insert(dev, false);
        }
    }

    fn flush(&mut self, ctx: &Context) {
        // A slot that changed drive takes two rounds (unmount, then mount).
        for _ in 0..3 {
            let messages = self.sync.pending();
            if messages.is_empty() {
                return;
            }
            for message in messages {
                match self.io.send(ctx, &message.text) {
                    SendResult::Ok => self.sync.sent(&message),
                    // The queue is full or gone: the next look tries again.
                    SendResult::Again => return,
                    SendResult::Error => {
                        ctx.log(format!("could not send {}", message.text));
                        return;
                    }
                }
            }
        }
    }

    fn act(&mut self, ctx: &Context, act: Act) {
        match act {
            Act::StartResponder => self.start_responder(ctx),
            Act::Bind => {
                let udc = self.udc().to_owned();
                let bound = self.io.bind(ctx, &udc);
                self.connection.bind_done(bound, ctx.now());
            }
            Act::Unbind => self.io.unbind(ctx),
            Act::StopResponder => {
                if let Some(pid) = self.responder.take() {
                    self.io.stop_responder(ctx, pid);
                }
                self.close_exit_fd(ctx); // an adopted one: its end needs no news
            }
            Act::BumpSerial => {
                let serial = parse_int(&ctx.value(SERIAL_KEY)).unwrap_or(0).wrapping_add(1);
                let serial = serial.to_string();
                ctx.set(SERIAL_KEY, serial);
            }
        }
    }

    fn run(&mut self, ctx: &Context) {
        for _ in 0..8 {
            let acts = self.connection.take();
            if acts.is_empty() {
                break;
            }
            for act in acts {
                self.act(ctx, act);
            }
        }
        // The debug link follows the configured gadget (parity-14).
        let configured = self.connection.configured();
        let want_link = self.debug && configured;
        if want_link != self.debug_link {
            self.debug_link = want_link;
            self.io.debug_link(ctx, want_link);
        }
        if !self.connection.active() && self.responder.is_none() {
            self.detach_all(ctx);
        }
        if configured {
            self.shown = true;
            self.flush(ctx);
        } else if std::mem::take(&mut self.shown) {
            self.write_out_drives(ctx);
        }
        // What a session that restarts needs to take the connection over.
        let kept = match self.responder {
            Some(_) => render_kept(&self.table, &self.bound, &self.sync.have),
            None => Vec::new(),
        };
        if kept != self.kept {
            self.io.write_kept(ctx, &kept);
            self.kept = kept;
        }
        self.publish(ctx);
        let mut next = self.connection.next_deadline();
        if self.connection.supported() && (self.connection.active() || self.cable_from_udc()) {
            next = next.min(ctx.now() + POLL_MS);
        }
        match next {
            crate::core::NEVER => ctx.cancel_timer(TICK),
            next => ctx.set_timer(TICK, next),
        }
    }

    fn publish(&self, ctx: &Context) {
        let connection = &self.connection;
        let (mut responder, mut state, mut debug) = (String::new(), String::new(), "off");
        if connection.supported() {
            responder = connection.responder().map_or(String::new(), |p| p.to_string());
            state = connection.state();
            debug = debug_state(self.debug, connection.configured());
        }
        // The responder first: whoever sees the state change then reads the pid that goes with it (Nano's transfer
        // counters; a reader that saw "unplugged" must not find the old pid).
        ctx.publish(RESPONDER_KEY, &responder);
        ctx.publish(STATE_KEY, &state);
        ctx.publish(DEBUG_STATE_KEY, debug);
    }

    fn debug_changed(&mut self, ctx: &Context, on: bool) {
        if !self.connection.supported() {
            // Read again by ensure_supported. Not run(): with no connection it has no deadline of its own and would
            // cancel TICK, which is the retry timer now.
            self.debug = on;
            self.publish(ctx);
            return;
        }
        if on != self.debug {
            self.debug = on;
            // The gadget's shape changes: a connection that is up ends and a new one starts (unbind, prepare again,
            // bind), as a responder restart does. A copy in flight is interrupted; Nano's notice says so
            // (fileTransferActive).
            if self.connection.active() {
                self.connection.restart(ctx.now());
            }
        }
        self.run(ctx);
    }
}

impl Module for Usb {
    fn name(&self) -> &'static str {
        "Usb"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb(VERB_PREFIX)
            .uevents("extcon")
            .uevents("udc")
            .watch(FIRST_FRAME_KEY)
            .watch(DEFERRED_DONE_KEY)
            .watch(VOLUMES_SERIAL_KEY)
            .watch(DEBUG_KEY)
            .sleep_step(SleepPhase::PreSuspend, SLEEP_RANK, STEP_OFF)
            .sleep_step(SleepPhase::PostWake, WAKE_RANK, STEP_ON);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.ensure_supported(ctx, true);
        true
    }

    fn stop(&mut self, ctx: &Context) {
        self.connection.stop();
        self.shown = false; // no child at a shutdown: rcK writes everything
        self.run(ctx);
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        if request.arg != TRANSFER_ON.as_bytes() {
            return refuse(format!("unknown request usb:{}", show(&request.arg)));
        }
        if !self.ensure_supported(ctx, true) {
            return refuse("unsupported");
        }
        self.connection.transfer_on(ctx.now());
        self.run(ctx);
        ok()
    }

    /// A udc or extcon uevent is the controller arriving (or its role changing): the moment an unsupported gadget may
    /// become supported.
    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        if !self.ensure_supported(ctx, true) {
            return;
        }
        self.read_cable(ctx);
        if self.connection.active() {
            self.read_udc_state(ctx);
        }
        self.run(ctx);
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        if key == DEBUG_KEY {
            self.debug_changed(ctx, value == b"1");
            return;
        }
        // Nano's first frame is a retry moment; a volumes change is not (it comes often at boot, and the timer and the
        // uevents already cover a controller arriving).
        let started = matches!(key, FIRST_FRAME_KEY | DEFERRED_DONE_KEY);
        let supported = self.connection.supported();
        if !supported && !(started && self.ensure_supported(ctx, true)) {
            return;
        }
        if started && value == b"1" {
            self.connection.set_ready(ctx.now());
        } else if key == VOLUMES_SERIAL_KEY {
            self.read_drives(ctx);
        }
        self.run(ctx);
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        // The retry timer, while unsupported
        if !self.ensure_supported(ctx, false) {
            return;
        }
        if self.cable_from_udc() {
            self.read_cable(ctx);
        }
        if self.connection.active() {
            self.read_udc_state(ctx);
        }
        self.connection.tick(ctx.now());
        self.run(ctx);
    }

    fn on_fd_ready(&mut self, ctx: &Context, fd: RawFd, _id: i32) {
        let mine = self.exit_fd.as_ref().map(|fd| fd.as_raw_fd());
        if mine == Some(fd) {
            self.close_exit_fd(ctx);
            self.responder_ended(ctx, self.responder.unwrap_or(0), "ended");
        }
    }

    fn on_sleep_step(&mut self, ctx: &Context, phase: SleepPhase, id: &str) {
        let (off, on) = (
            phase == SleepPhase::PreSuspend && id == STEP_OFF,
            phase == SleepPhase::PostWake && id == STEP_ON,
        );
        if !self.connection.supported() {
            // The wake is another moment the controller may have come up in its device role.
            if on {
                self.ensure_supported(ctx, true);
            }
            return;
        }
        if off {
            // The computer sees an unplug, before the sync; umtprd is never frozen while bound.
            self.connection.sleep();
            self.shown = false; // that sync writes the drives out
        } else if on {
            self.read_cable(ctx);
            self.connection.wake(ctx.now());
        }
        self.run(ctx);
    }

    fn release_drive(&mut self, ctx: &Context, id: &[u8]) -> Result<(), String> {
        if !self.connection.supported() || self.responder.is_none() {
            return Ok(());
        }
        let slot = self.table.slot_of(id);
        let Some(slot) = slot.filter(|slot| self.bound[*slot] != 0) else {
            return Ok(());
        };
        // The computer is told first (once it has configured the device), then the bind goes with a plain umount,
        // retried while umtprd still has a file of the drive open (mtp_plan.md 4.4).
        let generation = self.bound[slot];
        self.set_bound(ctx, slot, 0);
        let mut released = self.io.release_slot(ctx, slot);
        let mut waited: Ms = 0;
        while released == ReleaseResult::Busy && waited < RELEASE_WINDOW_MS {
            self.io.pause(ctx, RELEASE_RETRY_MS);
            waited += RELEASE_RETRY_MS;
            released = self.io.release_slot(ctx, slot);
        }
        let (word, why) = match released {
            ReleaseResult::Ok => {
                // The table lets the drive go now; a failed eject brings it back with the next volumes.json.
                self.drives.retain(|d| d.id != id);
                self.apply_drives(ctx);
                self.run(ctx);
                return Ok(());
            }
            ReleaseResult::Busy => ("busy", "busy: a computer is copying a file on it"),
            ReleaseResult::Error => ("stuck", "its file transfer slot could not be detached"),
        };
        // Still bound: the computer gets the drive back (mount: after the unmount: in the queue).
        self.set_bound(ctx, slot, generation);
        self.run(ctx);
        ctx.log(format!("eject of {}: its MTP slot is {word}", show(id)));
        Err(why.into())
    }
}
