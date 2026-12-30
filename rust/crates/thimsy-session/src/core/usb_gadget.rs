// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! USB file transfer's decisions (MTP-A, mtp_plan.md stage M4, sections 3.3 and 4.2 to 4.6; W40-D8c; DECISIONS.md
//! CU-W40-D8-3): the handheld is the USB device, uMTP-Responder (umtprd) answers the computer, and thimsy-session owns
//! the gadget and the responder. Pure: modules/usb.rs feeds it the cable, the UDC's state, the drives and the
//! responder's life, and does what it says through io/usb.rs.
//!
//!   - The cable. On the ARC the device port's PHY reports the cable through extcon: SDP (a computer's port), CDP (a
//!     computer's charging port), DCP (a charger) [guess at the line names the RK3566's inno-usb2 PHY uses; M0 reads
//!     them]. Only SDP and CDP are a computer. A device whose cable source is "udc" (device.json usb.gadget.cable)
//!     reads its UDC's state instead: any state but "not attached" counts as a computer, so it never sees a charger.
//!     That state is all a UDC reads until a gadget is bound, so such a device keeps the gadget bound while it waits
//!     for a cable ([`Connection::new`]).
//!   - One fresh umtprd per connection (section 4.2): at plug-in the module renders umtprd.conf from the slots as they
//!     are then, starts the responder, and binds the UDC, retried every 100 ms for up to 2 s while the kernel answers
//!     EBUSY (umtprd has not written its descriptors yet), then failed:bind. Unplug, a charger, sleep or the session's
//!     stop end it: unbind, then SIGTERM. A responder that ends while a computer is connected is started again after a
//!     back-off (1 s, 2 s, 5 s, 10 s, then every 30 s; back to 1 s after a connection that lasted 60 s).
//!   - Always on, as nano-144 (CU-W40-D8-2, PARITY PA-71): there is no switch and no "waiting" or "off" state. Nano's
//!     usb:transfer:on (the File Transfer row) keeps a connection that is up and tries a failed one again at once. The
//!     connection starts only after Nano's first frame (section 4.2 "When"), so a cable in at boot costs the boot
//!     nothing.
//!   - Sixteen fixed slots (section 4.4): "Game card" (the boot card's games partition), "SD card", "SD card 2" to "SD
//!     card 4" (the slot-2 card's partitions), "USB drive 1" to "USB drive 11" (every other kind). A drive takes the
//!     lowest free slot of its kind and keeps it while it stays mounted; one that finds its kind full is not offered
//!     (logged) until a slot of its kind empties.
//!   - Slot changes reach the running responder as "mount:<name>" and "unmount:<name>" (unquoted), only while the UDC
//!     reads "configured" ([`SlotSync`]). A slot that changed drive is unmounted and mounted again, so the computer
//!     never shows one drive's files under another's handle.
//!
//! The published state (sys.thimsy.usb.state): unplugged, charger, connecting (a computer is connected and the
//! connection is coming up, or is due once Nano has drawn), connected (the UDC is configured), failed:<why> (bind,
//! responder, start), until the next try.

use thimsy_base::json::Value;
use thimsy_base::show;

use super::bytes::{contains, trimmed, whole_number};
use super::{Ms, NEVER};

// ---- The contract (linux/docs/session.md, "Usb") --------------------------------------------------------------------

pub const VERB_PREFIX: &str = "usb:";
/// The request's text after "usb:"
pub const TRANSFER_ON: &str = "transfer:on";
pub const SUPPORTED_KEY: &str = "sys.thimsy.usb.supported";
pub const STATE_KEY: &str = "sys.thimsy.usb.state";
pub const RESPONDER_KEY: &str = "sys.thimsy.usb.responder";
pub const SERIAL_KEY: &str = "sys.thimsy.usb.serial";
/// USB Debugging (parity-14): SSH over a CDC NCM link beside MTP; "1" on.
pub const DEBUG_KEY: &str = "persist.thimsy.usb.debug";
/// [`debug_state`]
pub const DEBUG_STATE_KEY: &str = "sys.thimsy.usb.debug";
/// functions/ncm.usb0
pub const NCM_NAME: &str = "usb0";
/// The device's address; the computer gets [`DEBUG_PEER`].
pub const DEBUG_ADDRESS: &str = "10.73.0.1/30";
pub const DEBUG_PEER: &str = "10.73.0.2";
pub const UDHCPD_CONF: &str = "/run/thimsy/usb/udhcpd.conf";
pub const UDHCPD_PID: &str = "/run/thimsy/usb/udhcpd.pid";
pub const UDHCPD_LEASES: &str = "/run/thimsy/usb/udhcpd.leases";
// Read: Nano's first frame, the drives, the device's name, the release.
pub const FIRST_FRAME_KEY: &str = "sys.thimsy.nano.first_frame";
pub const VOLUMES_SERIAL_KEY: &str = "sys.thimsy.volumes.serial";
pub const VOLUMES_JSON: &str = "/run/thimsy/volumes.json";
pub const SYSTEM_NAME_KEY: &str = "sys.thimsy.system.name";
pub const BUILD_VERSION_KEY: &str = "ro.thimsy.build.version";

// ---- Paths ----------------------------------------------------------------------------------------------------------

pub const CONFIGFS: &str = "/sys/kernel/config";
pub const GADGET_DIR: &str = "/sys/kernel/config/usb_gadget/thimsy";
pub const RUN_DIR: &str = "/run/thimsy/usb";
pub const FFS_DIR: &str = "/run/thimsy/usb/ffs";
/// functions/ffs.mtp; mount -t functionfs mtp
pub const FFS_NAME: &str = "mtp";
pub const CONF_FILE: &str = "/run/thimsy/usb/umtprd.conf";
pub const PID_FILE: &str = "/run/thimsy/usb/umtprd.pid";
/// What the running responder and the slot binds hold, kept for a session that restarts ([`render_kept`]).
pub const KEPT_FILE: &str = "/run/thimsy/usb/slots";
pub const SLOT_ROOT: &str = "/run/thimsy/mtp";
/// umtprd's POSIX message queue
pub const QUEUE_NAME: &str = "/umtprd";
/// The queue holds 20 messages (umtprd 1.8.1, src/msgqueue.c; 128 bytes each, well under msgsize_max's 8192), and the
/// kernel lets a process that is not root ask for at most msg_max, 10 by default: umtprd, as nano, got EINVAL and ended
/// at once.
pub const QUEUE_MAX_SYSCTL: &str = "/proc/sys/fs/mqueue/msg_max";
pub const QUEUE_MESSAGES: i64 = 20;
/// Buildroot's umtprd.mk installs it here [guess until the first image; the E2E's tool directory stands in for it].
pub const RESPONDER_PATH: &str = "/usr/sbin/umtprd";
pub const LOG_FILE: &str = "/run/thimsy/log/umtprd.log";
/// The responder's user: Nano's, nano, since OA-27's switch (W40-D14c; mtp_plan.md 4.2 "The responder's process", in
/// step with session.rs and the other modules' RUN_AS_NANO). Nano's transfer watch reads /proc/<umtprd>/task/<tid>/io,
/// which the kernel shows only to the process's own user (or to one with CAP_SYS_PTRACE): with a root umtprd, a nano
/// Nano read nothing, never saw a transfer, and the device could sleep in the middle of a copy. As nano, umtprd also
/// creates a PC's files on an ext4 drive as nano, as the plan says.
pub const RUN_AS_NANO: bool = true;

/// FunctionFS's mount options: "" for a root responder, else the ones that give ep0 and the endpoint files to the
/// responder's user (0600; mtp_plan.md 3.3 and its reference 21, f_fs.c's options).
pub fn ffs_mount_data(as_nano: bool, uid: u32, gid: u32) -> String {
    if as_nano {
        format!("uid={uid},gid={gid}")
    } else {
        String::new()
    }
}

// The unit's serial: the published file first, then the device tree's. /run/thimsy is a folder Nano's user can make a
// name in, so the published file counts only as a regular file of the session's own user (io/usb.rs): never a link, a
// FIFO, or a file nano put there.
pub const UNIT_SERIAL_DIR: &str = "/run/thimsy";
pub const UNIT_SERIAL_NAME: &str = "unit-serial";
pub const UNIT_SERIAL_MAX: usize = 256;
pub const DEVICE_TREE_SERIAL: &str = "/proc/device-tree/serial-number";

/// The names a computer sees (nano-144 brand-8: the manufacturer is "Thimsy").
pub const MANUFACTURER: &str = "Thimsy";
pub const FALLBACK_NAME: &str = "Thimsy";
/// Linux Foundation's "PTP Gadget", as ROCKNIX (mtp_plan.md 3.3: for the alpha and Phase 0; a pid.codes id for v1).
pub const VENDOR_ID: u16 = 0x1d6b;
pub const PRODUCT_ID: u16 = 0x0100;
/// Multifunction Composite Gadget, while NCM is linked
pub const COMPOSITE_PRODUCT_ID: u16 = 0x0104;

// ---- Timing ---------------------------------------------------------------------------------------------------------

/// The first bind try, after the responder starts
pub const BIND_FIRST_MS: Ms = 100;
pub const BIND_RETRY_MS: Ms = 100;
/// Then failed:bind [guess; M0]
pub const BIND_WINDOW_MS: Ms = 2000;
/// An eject's plain umount of the slot, retried this long [guess; M0]
pub const RELEASE_WINDOW_MS: Ms = 2000;
pub const RELEASE_RETRY_MS: Ms = 100;
/// The UDC's state, while a connection is up or coming up
pub const POLL_MS: Ms = 1000;
/// An unsupported gadget is looked at again this often ...
pub const SUPPORTED_RETRY_MS: Ms = 5000;
/// ... and this many times (a minute) after the start or an event (modules/usb.rs).
pub const SUPPORTED_RETRIES: u32 = 12;
/// A connection this long resets the back-off.
pub const STEADY_MS: Ms = 60000;
/// usb.gadget.cable "udc": the wait between a host's leaving and the next responder.
pub const UDC_RESTART_MS: Ms = 1000;

/// The back-off before the n-th try again (n from 1).
pub fn retry_delay(failures: u32) -> Ms {
    match failures {
        0 | 1 => 1000,
        2 => 2000,
        3 => 5000,
        4 => 10000,
        _ => 30000,
    }
}

// ---- The cable ------------------------------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Cable {
    #[default]
    None,
    Sdp,
    Cdp,
    Dcp,
}

impl Cable {
    pub fn name(self) -> &'static str {
        match self {
            Self::None => "none",
            Self::Sdp => "sdp",
            Self::Cdp => "cdp",
            Self::Dcp => "dcp",
        }
    }

    pub fn is_computer(self) -> bool {
        matches!(self, Self::Sdp | Self::Cdp)
    }
}

/// An extcon device's state file ("USB=1\nUSB-HOST=0\nSDP=1\n..."): its USB cable. None when the file has no USB
/// device-side line (USB, SDP, CDP or DCP), so it is some other extcon (a jack, the host port's). DCP wins over the
/// others (a charger), then CDP, then SDP or USB.
pub fn extcon_cable(text: &[u8]) -> Option<Cable> {
    let (mut usb, mut sdp, mut cdp, mut dcp) = (None, None, None, None);
    for line in text.split(|c| *c == b'\n') {
        let line = trimmed(line);
        let Some(eq) = line.iter().position(|c| *c == b'=') else {
            continue;
        };
        let seen = match trimmed(&line[..eq]) {
            b"USB" => &mut usb,
            b"SDP" => &mut sdp,
            b"CDP" => &mut cdp,
            b"DCP" => &mut dcp,
            _ => continue,
        };
        *seen = Some(trimmed(&line[eq + 1..]) == b"1");
    }
    usb.or(sdp).or(cdp).or(dcp)?;
    let on = |line: Option<bool>| line == Some(true);
    Some(if on(dcp) {
        Cable::Dcp
    } else if on(cdp) {
        Cable::Cdp
    } else if on(sdp) || on(usb) {
        Cable::Sdp
    } else {
        Cable::None
    })
}

/// The extcon to read, of every extcon's state file: the first that shows a cable, or else the first with a USB
/// device-side line ("" for none). A unit can have two with such a line (the device port's PHY and the host port's,
/// which reads USB=0 for ever); the first one alone could be the wrong one.
pub fn pick_extcon<T: AsRef<[u8]>>(states: &[T]) -> &[u8] {
    let usb = || {
        let states = states.iter().map(AsRef::as_ref);
        states.filter_map(|text| Some((text, extcon_cable(text)?)))
    };
    let picked = usb()
        .find(|(_, cable)| *cable != Cable::None)
        .or_else(|| usb().next());
    picked.map_or(b"", |(text, _)| text)
}

/// A UDC's state file (/sys/class/udc/<udc>/state) as the cable, for usb.gadget.cable "udc".
pub fn udc_cable(state: &[u8]) -> Cable {
    match trimmed(state) {
        b"" | b"not attached" => Cable::None,
        _ => Cable::Sdp,
    }
}

// ---- device.json's usb.gadget (linux/schema/device.d/usb.schema.json) -----------------------------------------------

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum CableSource {
    #[default]
    Extcon,
    Udc,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Gadget {
    /// Such as "fcc00000.usb"
    pub udc: String,
    pub cable: CableSource,
    pub max_speed: &'static str,
}

/// Why not, when there is no block, its udc is missing or not a plain name, or it asks for what is not built (a role
/// other than peripheral, an unknown cable source or speed).
pub fn gadget_from(device: &Value) -> Result<Gadget, String> {
    let gadget = &device["usb"]["gadget"];
    if !matches!(gadget, Value::Object(_)) {
        return Err("device.json has no usb.gadget block".into());
    }
    let text = |name: &str, default: &'static str| {
        let value = gadget[name].as_bytes();
        value.unwrap_or(default.as_bytes()).to_vec()
    };
    let udc = String::from_utf8(text("udc", ""))
        .ok()
        .filter(|udc| plain_name(udc))
        .ok_or("usb.gadget.udc is missing or not a plain name")?;
    let role = text("role", "peripheral");
    if role != b"peripheral" {
        let role = show(&role);
        return Err(format!(
            "usb.gadget.role {role} is not built (only peripheral)"
        ));
    }
    let cable = match &text("cable", "extcon")[..] {
        b"extcon" => CableSource::Extcon,
        b"udc" => CableSource::Udc,
        other => return Err(format!("usb.gadget.cable {} is not known", show(other))),
    };
    let max_speed = match &text("max_speed", "high-speed")[..] {
        b"full-speed" => "full-speed",
        b"high-speed" => "high-speed",
        b"super-speed" => "super-speed",
        other => {
            let speed = show(other);
            return Err(format!("usb.gadget.max_speed {speed} is not known"));
        }
    };
    Ok(Gadget {
        udc,
        cable,
        max_speed,
    })
}

fn plain_name(name: &str) -> bool {
    let plain = |c: u8| c.is_ascii_alphanumeric() || b"._:-".contains(&c);
    (1..=64).contains(&name.len()) && name.bytes().all(plain)
}

// ---- Slots ----------------------------------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SlotKind {
    Game,
    Sd,
    Usb,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct SlotDef {
    /// Under [`SLOT_ROOT`]
    pub dir: &'static str,
    /// The storage's name on the computer, and in mount: and unmount:
    pub name: &'static str,
    pub kind: SlotKind,
}

/// All that uMTP allows (MAX_STORAGE_NB)
pub const SLOT_COUNT: usize = 16;

pub const SLOTS: [SlotDef; SLOT_COUNT] = {
    const fn slot(dir: &'static str, name: &'static str, kind: SlotKind) -> SlotDef {
        SlotDef { dir, name, kind }
    }
    use SlotKind::{Game, Sd, Usb};
    [
        slot("game", "Game card", Game),
        slot("sd", "SD card", Sd),
        slot("sd2", "SD card 2", Sd),
        slot("sd3", "SD card 3", Sd),
        slot("sd4", "SD card 4", Sd),
        slot("usb1", "USB drive 1", Usb),
        slot("usb2", "USB drive 2", Usb),
        slot("usb3", "USB drive 3", Usb),
        slot("usb4", "USB drive 4", Usb),
        slot("usb5", "USB drive 5", Usb),
        slot("usb6", "USB drive 6", Usb),
        slot("usb7", "USB drive 7", Usb),
        slot("usb8", "USB drive 8", Usb),
        slot("usb9", "USB drive 9", Usb),
        slot("usb10", "USB drive 10", Usb),
        slot("usb11", "USB drive 11", Usb),
    ]
};

pub fn slot_path(slot: usize) -> String {
    format!("{SLOT_ROOT}/{}", SLOTS[slot].dir)
}

/// A mounted drive from volumes.json (linux/docs/session.md): only state "mounted" with an id and a /storage path.
/// Everything else (checking, ejected, duplicate ...) is never offered.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Drive {
    pub id: Vec<u8>,
    pub path: Vec<u8>,
    /// sd, usb, virtio, other
    pub kind: Vec<u8>,
    pub boot_disk: bool,
    /// Read-only for Nano: "read_only" (the device), or "ownership" needs_decision, declined or fs_error (an ext4 drive
    /// mounted read-only for nano). The computer gets no more than Nano.
    pub read_only: bool,
    /// Its block device, /dev/<name>; empty when volumes.json gives none
    pub dev: Vec<u8>,
}

impl Drive {
    /// The boot card's drive is the game card; another sd drive is an SD card; anything else a USB drive.
    pub fn slot_kind(&self) -> SlotKind {
        if self.boot_disk {
            SlotKind::Game
        } else if self.kind == b"sd" {
            SlotKind::Sd
        } else {
            SlotKind::Usb
        }
    }
}

/// Whether a path is under a folder (named with its last '/') and stays there.
fn stays_in(path: &[u8], folder: &str) -> bool {
    path.starts_with(folder.as_bytes()) && !contains(path, "..")
}

pub fn mounted_drives(volumes: &Value) -> Vec<Drive> {
    let drive = |volume: &Value| {
        let text = |name: &str| volume[name].as_bytes().unwrap_or_default();
        let (id, path, dev) = (text("id"), text("path"), text("dev"));
        if text("state") != b"mounted" || id.is_empty() || !stays_in(path, "/storage/") {
            return None;
        }
        // Read-only for Nano is read-only for the computer: the device itself (a card's lock switch), or an ext4 drive
        // the session mounted read-only for nano (OA-29: no decision yet, declined, or a filesystem that went
        // read-only). The slot's bind takes its flags from this, not from the mount it binds, so a drive left out here
        // would be writable through MTP.
        let not_nanos = matches!(
            text("ownership"),
            b"needs_decision" | b"declined" | b"fs_error"
        );
        Some(Drive {
            id: id.to_vec(),
            path: path.to_vec(),
            kind: text("kind").to_vec(),
            boot_disk: volume["boot_disk"].as_bool(false),
            read_only: volume["read_only"].as_bool(false) || not_nanos,
            dev: Some(dev)
                .filter(|dev| stays_in(dev, "/dev/"))
                .unwrap_or_default()
                .to_vec(),
        })
    };
    let volumes = volumes["volumes"].elements();
    volumes.iter().filter_map(drive).collect()
}

/// A drive in a slot.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SlotFill {
    pub id: Vec<u8>,
    /// Its /storage path
    pub path: Vec<u8>,
    pub read_only: bool,
    /// Which filling this is, from 1: a new drive in the slot is a new one
    pub generation: u64,
}

/// A generation for each slot, 0 for an empty one.
pub type Generations = [u64; SLOT_COUNT];

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SlotChange {
    pub slot: usize,
    pub before: Option<SlotFill>,
    pub after: Option<SlotFill>,
}

/// Which drive is in which slot.
#[derive(Debug, Default)]
pub struct SlotTable {
    fills: [Option<SlotFill>; SLOT_COUNT],
    /// Fillings so far
    count: u64,
}

impl SlotTable {
    /// The drives mounted now: a drive still mounted (same id, path and read-only flag) keeps its slot, one that went
    /// empties its slot, a new one takes the lowest free slot of its kind. The changes in slot order, emptyings before
    /// fillings, and the ids that found no slot. `replaced`: the slots whose drive is mounted anew at the same path (a
    /// card pulled and put in again unseen, io/usb.rs slot_is_current): a new filling, though nothing in volumes.json
    /// differs.
    pub fn update(
        &mut self,
        drives: &[Drive],
        replaced: &[bool; SLOT_COUNT],
    ) -> (Vec<SlotChange>, Vec<Vec<u8>>) {
        let mut waiting: Vec<&Drive> = drives.iter().collect();
        let mut emptied = Vec::new();
        for (slot, fill) in self.fills.iter_mut().enumerate() {
            let Some(old) = fill else { continue };
            let same = |d: &&Drive| {
                d.id == old.id
                    && d.path == old.path
                    && d.read_only == old.read_only
                    && d.slot_kind() == SLOTS[slot].kind
            };
            match waiting.iter().position(same).filter(|_| !replaced[slot]) {
                Some(kept) => {
                    waiting.remove(kept);
                }
                None => emptied.push(SlotChange {
                    slot,
                    before: fill.take(),
                    after: None,
                }),
            }
        }
        let mut filled = Vec::new();
        let mut unplaced = Vec::new();
        for drive in waiting {
            let free = |s: &usize| SLOTS[*s].kind == drive.slot_kind() && self.fills[*s].is_none();
            let Some(slot) = (0..SLOT_COUNT).find(free) else {
                unplaced.push(drive.id.clone());
                continue;
            };
            // One change for a slot that changed drive, from the old to the new.
            let old = emptied.iter().position(|change| change.slot == slot);
            let before = old.and_then(|i| emptied.remove(i).before);
            self.seed(slot, &drive.id, &drive.path, drive.read_only);
            filled.push(SlotChange {
                slot,
                before,
                after: self.fills[slot].clone(),
            });
        }
        emptied.append(&mut filled);
        (emptied, unplaced)
    }

    pub fn at(&self, slot: usize) -> Option<&SlotFill> {
        self.fills[slot].as_ref()
    }

    /// Fills a slot; also for a session that adopts a live connection and puts back what the slot held
    /// ([`render_kept`]). The filling's new generation.
    pub fn seed(&mut self, slot: usize, id: &[u8], path: &[u8], read_only: bool) -> u64 {
        self.count += 1;
        self.fills[slot] = Some(SlotFill {
            id: id.to_vec(),
            path: path.to_vec(),
            read_only,
            generation: self.count,
        });
        self.count
    }

    /// The slot that holds the drive.
    pub fn slot_of(&self, id: &[u8]) -> Option<usize> {
        let holds = |fill: &Option<SlotFill>| fill.as_ref().is_some_and(|f| f.id == id);
        self.fills.iter().position(holds)
    }

    /// Each slot's generation, for [`SlotSync`].
    pub fn generations(&self) -> Generations {
        std::array::from_fn(|slot| self.at(slot).map_or(0, |f| f.generation))
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SlotMessage {
    pub slot: usize,
    /// "mount:SD card" or "unmount:SD card"
    pub text: String,
    /// The slot's state in the responder once it is handled
    then: u64,
}

/// What the running responder has in each slot against what the session wants (section 4.2). A new responder starts
/// with the slots as wanted, since its config was rendered from them.
#[derive(Debug, Default)]
pub struct SlotSync {
    pub have: Generations,
    pub want: Generations,
}

impl SlotSync {
    /// In an adopted responder's [`Self::have`]: a drive that it still shows and that is no longer bound, so an unmount
    /// comes first.
    pub const STALE: u64 = u64::MAX;

    pub fn new(slots: &Generations) -> Self {
        Self {
            have: *slots,
            want: *slots,
        }
    }

    /// The next message for each slot that differs: an unmount first when the slot had another drive, else a mount.
    /// Send them in order; after each one sent, [`Self::sent`]. Ask again after: a slot that changed drive needs two
    /// rounds.
    pub fn pending(&self) -> Vec<SlotMessage> {
        let differs = |slot: &usize| self.have[*slot] != self.want[*slot];
        let message = |slot: usize| {
            let (what, then) = match self.have[slot] {
                0 => ("mount", self.want[slot]),
                _ => ("unmount", 0),
            };
            SlotMessage {
                slot,
                text: format!("{what}:{}", SLOTS[slot].name),
                then,
            }
        };
        (0..SLOT_COUNT).filter(differs).map(message).collect()
    }

    pub fn sent(&mut self, message: &SlotMessage) {
        self.have[message.slot] = message.then;
    }

    pub fn in_step(&self) -> bool {
        self.have == self.want
    }
}

// ---- What a session that restarts finds -----------------------------------------------------------------------------

/// What the responder shows of a slot.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Shown {
    #[default]
    None,
    /// The bound drive
    Same,
    /// A drive that is no longer bound
    Stale,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct KeptSlot {
    pub slot: usize,
    pub bound: bool,
    pub shown: Shown,
    pub read_only: bool,
    pub id: Vec<u8>,
    pub path: Vec<u8>,
}

/// One line per slot that is bound or that the responder still shows:
///   `<slot> TAB <bound 0|1> TAB <responder none|same|stale> TAB <ro 0|1> TAB <id> TAB <path>`
pub fn render_kept(table: &SlotTable, bound: &Generations, have: &Generations) -> Vec<u8> {
    let mut out = Vec::new();
    for slot in 0..SLOT_COUNT {
        let fill = table.at(slot).filter(|f| f.generation == bound[slot]);
        let shown = match (have[slot], fill) {
            (0, None) => continue,
            (0, _) => "none",
            (have, Some(fill)) if have == fill.generation => "same",
            _ => "stale",
        };
        let read_only = u8::from(fill.is_some_and(|f| f.read_only));
        let start = format!(
            "{slot}\t{}\t{shown}\t{read_only}\t",
            u8::from(fill.is_some())
        );
        let (id, path) = fill.map_or((&b"-"[..], &b"-"[..]), |f| (&f.id, &f.path));
        out.extend([start.as_bytes(), id, b"\t", path, b"\n"].concat());
    }
    out
}

/// Lines that do not parse, or name a path outside /storage, are left out.
pub fn parse_kept(text: &[u8]) -> Vec<KeptSlot> {
    text.split(|c| *c == b'\n').filter_map(kept_slot).collect()
}

fn kept_slot(line: &[u8]) -> Option<KeptSlot> {
    let fields: Vec<&[u8]> = line.split(|c| *c == b'\t').collect();
    let [slot, bound, shown, read_only, id, path] = fields[..] else {
        return None;
    };
    let slot = usize::try_from(whole_number(slot, 2)?).ok()?;
    let bound = match bound {
        b"0" => false,
        b"1" => true,
        _ => return None,
    };
    let shown = match shown {
        b"none" => Shown::None,
        b"same" => Shown::Same,
        b"stale" => Shown::Stale,
        _ => return None,
    };
    let usable = if bound {
        !matches!(id, b"" | b"-") && stays_in(path, "/storage/")
    } else {
        // Neither bound nor shown: nothing to keep.
        shown == Shown::Stale
    };
    let of_bound = |text: &[u8]| if bound { text.to_vec() } else { Vec::new() };
    (slot < SLOT_COUNT && usable).then(|| KeptSlot {
        slot,
        bound,
        shown,
        read_only: read_only == b"1",
        id: of_bound(id),
        path: of_bound(path),
    })
}

// ---- umtprd.conf ----------------------------------------------------------------------------------------------------

#[derive(Clone, Debug, Default)]
pub struct ConfInfo {
    /// The name the computer shows: the system name, else "Thimsy"
    pub product: Vec<u8>,
    /// [`serial_for`]'s; "" leaves the line out
    pub serial: String,
    /// The release
    pub version: Vec<u8>,
}

/// uMTP's config: loop_on_disconnect 0 (one responder per connection), the sixteen slots in order ("rw,removable", with
/// ",notmounted" for an empty one and "ro,removable" for a filled one whose drive is read-only), the strings,
/// FunctionFS endpoints under [`FFS_DIR`]. sync_when_close is left out (0: nano-144 mtpjam-4, no fsync per file). The
/// config is read once, when the responder starts: a slot filled or changed during the connection keeps the access of
/// its line until the next one, and the slot's own bind (io/usb.rs bind_slot) is what refuses a write meanwhile.
pub fn render_conf(
    info: &ConfInfo,
    filled: &[bool; SLOT_COUNT],
    read_only: &[bool; SLOT_COUNT],
) -> Vec<u8> {
    let mut conf = Vec::new();
    let mut line = |text: String| conf.extend([text.as_bytes(), b"\n"].concat());
    line("# Written by thimsy-session for one connection (linux/docs/session.md, Usb).".into());
    line("loop_on_disconnect 0".into());
    for (slot, def) in SLOTS.iter().enumerate() {
        let access = match (filled[slot], read_only[slot]) {
            (true, true) => "ro,removable",
            (true, false) => "rw,removable",
            (false, _) => "rw,removable,notmounted",
        };
        let path = slot_path(slot);
        line(format!("storage \"{path}\" \"{}\" \"{access}\"", def.name));
    }
    let mut quoted = |name: &str, value: &[u8]| {
        conf.extend([name.as_bytes(), b" \"", value, b"\"\n"].concat());
    };
    let named = |text: &[u8]| match conf_string(text) {
        text if text.is_empty() => FALLBACK_NAME.into(),
        text => text,
    };
    quoted("manufacturer", MANUFACTURER.as_bytes());
    quoted("product", &named(&info.product));
    let serial = conf_string(info.serial.as_bytes());
    if !serial.is_empty() {
        quoted("serial", &serial);
    }
    quoted("firmware_version", &named(&info.version));
    quoted("mtp_extensions", b"microsoft.com: 1.0; android.com: 1.0;");
    quoted("interface", b"MTP");
    conf.extend(
        format!(
            "usb_vendor_id 0x{VENDOR_ID:04X}\nusb_product_id 0x{PRODUCT_ID:04X}\n\
             usb_class 0x6\nusb_subclass 0x1\nusb_protocol 0x1\nusb_functionfs_mode 0x1\n\
             usb_dev_path \"{FFS_DIR}/ep0\"\nusb_epin_path \"{FFS_DIR}/ep1\"\n\
             usb_epout_path \"{FFS_DIR}/ep2\"\nusb_epint_path \"{FFS_DIR}/ep3\"\n\
             usb_max_packet_size 0x200\n"
        )
        .bytes(),
    );
    conf
}

/// A string fit for a quoted uMTP value: no '"' (it toggles quoting), no '#' (it ends the line even inside quotes,
/// mtp_cfg.c is_end_line), no control character; cut to 126 bytes at a whole UTF-8 character.
pub fn conf_string(text: &[u8]) -> Vec<u8> {
    const MOST: usize = 126;
    let fits = |c: &u8| !matches!(c, b'"' | b'#' | 0x7f) && *c >= 0x20;
    let mut out: Vec<u8> = text.iter().copied().filter(fits).collect();
    if out.len() > MOST {
        let starts = |i: &usize| out[*i] & 0xC0 != 0x80;
        let end = (1..=MOST).rev().find(starts).unwrap_or(0);
        out.truncate(end);
    }
    out
}

/// The gadget's serial number: a hash of the unit's serial (FNV-1a's steps, 64 bits, 16 upper-case hex digits), so a
/// computer keeps one identity per unit without the chip's serial going to it. "" for "" (no serial: the gadget has
/// none).
pub fn serial_for(unit_serial: &[u8]) -> String {
    let mut serial = trimmed(unit_serial);
    // The device tree's serial-number ends in a NUL.
    while let [rest @ .., 0] = serial {
        serial = rest;
    }
    if serial.is_empty() {
        return String::new();
    }
    // Not FNV's own offset (14695981039346656037): a digit was lost. It stays, since a computer knows the unit by the
    // result.
    const OFFSET: u64 = 1469598103934665603;
    let step = |hash: u64, c: &u8| (hash ^ u64::from(*c)).wrapping_mul(1099511628211);
    let hash = b"thimsy-usb:".iter().chain(serial).fold(OFFSET, step);
    format!("{hash:016X}")
}

// ---- USB Debugging (parity-14) --------------------------------------------------------------------------------------

/// What the gadget holds, with debugging off or on.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct GadgetPlan {
    /// configfs function names, in link order
    pub functions: &'static [&'static str],
    pub product_id: u16,
    pub configuration: &'static str,
    /// The device descriptor's class, subclass and protocol: 0/0/0 (each interface says its own) for MTP alone;
    /// Miscellaneous, Common Class, Interface Association Descriptor while composite, which Windows' composite driver
    /// needs to bind an interface-association function such as NCM beside MTP.
    pub device_class: [u8; 3],
}

pub fn gadget_plan(debug: bool) -> GadgetPlan {
    if debug {
        GadgetPlan {
            functions: &["ffs.mtp", "ncm.usb0"],
            // So a computer does not reuse the MTP-only binding.
            product_id: COMPOSITE_PRODUCT_ID,
            configuration: "MTP + Debug",
            device_class: [0xEF, 0x02, 0x01],
        }
    } else {
        GadgetPlan {
            functions: &["ffs.mtp"],
            product_id: PRODUCT_ID,
            configuration: "MTP",
            device_class: [0, 0, 0],
        }
    }
}

/// sys.thimsy.usb.debug's value: "waiting" for a computer, "up" once configured with NCM linked.
pub fn debug_state(debug: bool, configured: bool) -> &'static str {
    match (debug, configured) {
        (false, _) => "off",
        (true, false) => "waiting",
        (true, true) => "up",
    }
}

/// BusyBox udhcpd's config, on the NCM function's network device (which the kernel names usb%d:
/// functions/ncm.usb0/ifname). The cable is the whole network: a /30, serving the one computer only, with no router or
/// DNS (the computer keeps its own Internet route). Its leases and pid stay in the run folder.
pub fn render_udhcpd_conf(interface: &str) -> String {
    let interface = if interface.is_empty() {
        NCM_NAME
    } else {
        interface
    };
    format!(
        "start {DEBUG_PEER}\nend {DEBUG_PEER}\ninterface {interface}\noption subnet 255.255.255.252\n\
         max_leases 1\nlease_file {UDHCPD_LEASES}\n"
    )
}

// ---- The connection -------------------------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Act {
    StartResponder,
    Bind,
    Unbind,
    StopResponder,
    BumpSerial,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BindResult {
    Ok,
    Busy,
    Error,
}

#[derive(Clone, Copy, Debug)]
enum Phase {
    Down,
    Starting,
    Binding {
        responder: i32,
        /// The next try; [`NEVER`] while one is under way
        at: Ms,
        until: Ms,
    },
    /// The gadget is bound.
    Up {
        responder: i32,
        since: Ms,
        /// The UDC reads "configured".
        configured: bool,
        /// With the cable read from the UDC: this connection has shown a host.
        host_seen: bool,
    },
    Backoff {
        retry_at: Ms,
        why: &'static str,
    },
}

#[derive(Debug)]
pub struct Connection {
    supported: bool,
    cable_from_udc: bool,
    /// With the cable read from the UDC: no new responder before this
    start_at: Ms,
    ready: bool,
    asleep: bool,
    cable: Cable,
    phase: Phase,
    failures: u32,
    acts: Vec<Act>,
}

impl Connection {
    /// `supported`: device.json has a usable gadget block and its UDC exists. Unsupported, nothing ever starts.
    ///
    /// `cable_from_udc`: the cable is the UDC's state (usb.gadget.cable "udc"). A UDC reads "not attached" for as long
    /// as no gadget is bound to it, so such a device cannot wait for a cable before it binds: once Nano has drawn, the
    /// responder runs and the gadget stays bound, awake, and the state reads "unplugged" until the UDC shows a host.
    /// When a host that was seen goes, the connection ends as at any unplug and the next one starts [`UDC_RESTART_MS`]
    /// later (the old responder is only signalled, and must have closed ep0 first). A responder that ends is started
    /// again after the back-off, cable or not.
    pub fn new(supported: bool, cable_from_udc: bool) -> Self {
        Self {
            supported,
            cable_from_udc,
            start_at: 0,
            ready: false,
            asleep: false,
            cable: Cable::None,
            phase: Phase::Down,
            failures: 0,
            acts: Vec::new(),
        }
    }

    /// Nano has drawn its first frame: connections may start (latched).
    pub fn set_ready(&mut self, now: Ms) {
        self.ready = true;
        self.evaluate(now);
    }

    pub fn set_cable(&mut self, cable: Cable, now: Ms) {
        self.cable = cable;
        if self.cable_from_udc {
            // The gadget is bound before any cable (`new` says why): only a host that was seen and went ends the
            // connection; a failed one keeps its back-off.
            if let Phase::Up { host_seen, .. } = &mut self.phase {
                if cable.is_computer() {
                    *host_seen = true;
                } else if *host_seen {
                    self.end(true);
                    self.start_at = now + UDC_RESTART_MS;
                }
            }
            self.evaluate(now);
        } else if cable.is_computer() {
            self.evaluate(now);
        } else {
            self.end(true);
            self.failures = 0;
        }
    }

    /// The UDC's state file, read while a connection is up.
    pub fn set_udc_state(&mut self, state: &[u8]) {
        if let Phase::Up { configured, .. } = &mut self.phase {
            *configured = trimmed(state) == b"configured";
        }
    }

    /// After [`Act::StartResponder`]: the responder's pid, or None when it could not start.
    pub fn started(&mut self, pid: Option<i32>, now: Ms) {
        if !matches!(self.phase, Phase::Starting) {
            return;
        }
        match pid {
            None => self.fail("start", now),
            Some(responder) => {
                self.phase = Phase::Binding {
                    responder,
                    at: now + BIND_FIRST_MS,
                    until: now + BIND_WINDOW_MS,
                }
            }
        }
    }

    /// A responder ended (any pid; one this connection no longer runs is ignored).
    pub fn exited(&mut self, pid: i32, now: Ms) {
        if self.responder() != Some(pid) {
            return;
        }
        if let Phase::Up {
            since, host_seen, ..
        } = self.phase
        {
            if now - since >= STEADY_MS {
                self.failures = 0;
            }
            // Closing its ep0 has made FunctionFS unbind the gadget; unbind anyway, so the next bind is clean.
            self.acts.push(Act::Unbind);
            if !self.cable_from_udc || host_seen {
                self.acts.push(Act::BumpSerial);
            }
        }
        self.phase = Phase::Down;
        if (self.cable_from_udc || self.cable.is_computer()) && !self.asleep {
            self.fail("responder", now);
        }
    }

    /// After [`Act::Bind`].
    pub fn bind_done(&mut self, result: BindResult, now: Ms) {
        let Phase::Binding {
            responder,
            at,
            until,
        } = &mut self.phase
        else {
            return;
        };
        match result {
            BindResult::Ok => {
                self.phase = Phase::Up {
                    responder: *responder,
                    since: now,
                    configured: false,
                    host_seen: false,
                }
            }
            BindResult::Busy if now < *until => *at = now + BIND_RETRY_MS,
            BindResult::Busy | BindResult::Error => self.fail("bind", now),
        }
    }

    /// The device sleeps: the connection ends first.
    pub fn sleep(&mut self) {
        self.asleep = true;
        self.end(true);
    }

    /// It wakes ([`Self::set_cable`] with a fresh read first).
    pub fn wake(&mut self, now: Ms) {
        self.asleep = false;
        self.failures = 0;
        self.evaluate(now);
    }

    /// Nano's usb:transfer:on: a failed connection is tried again now; anything else is kept.
    pub fn transfer_on(&mut self, now: Ms) {
        if matches!(self.phase, Phase::Backoff { .. }) {
            self.phase = Phase::Down;
            self.failures = 0;
        }
        self.evaluate(now);
    }

    /// The gadget's shape changed (USB Debugging toggled, parity-14): a connection that is up ends and a new one
    /// starts, as a responder restart does.
    pub fn restart(&mut self, now: Ms) {
        self.end(true);
        self.failures = 0;
        if self.cable_from_udc {
            // The old responder closes ep0 first.
            self.start_at = now + UDC_RESTART_MS;
        }
        self.evaluate(now);
    }

    /// The session stops: the connection ends.
    pub fn stop(&mut self) {
        self.end(true);
        self.supported = false;
    }

    /// A session that restarts found the UDC bound to the gadget and its umtprd alive: the connection is up as it was
    /// (the UDC's state follows with set_udc_state, the cable with set_cable). Nano's first frame is taken as drawn:
    /// the connection could not exist otherwise.
    pub fn adopt(&mut self, responder: i32, now: Ms) {
        if !self.supported || responder <= 0 {
            return;
        }
        self.ready = true;
        self.asleep = false;
        self.failures = 0;
        self.start_at = 0;
        self.phase = Phase::Up {
            responder,
            since: now,
            configured: false,
            host_seen: false,
        };
    }

    /// Runs what is due at `now` (a bind try, a retry).
    pub fn tick(&mut self, now: Ms) {
        match &mut self.phase {
            Phase::Binding { at, .. } if now >= *at => {
                *at = NEVER;
                self.acts.push(Act::Bind);
            }
            Phase::Backoff { retry_at, .. } if now >= *retry_at => {
                self.phase = Phase::Down;
                self.evaluate(now);
            }
            _ => {}
        }
        if self.cable_from_udc {
            // A start that waited for start_at.
            self.evaluate(now);
        }
    }

    /// What to do, in order, since the last call.
    pub fn take(&mut self) -> Vec<Act> {
        std::mem::take(&mut self.acts)
    }

    pub fn supported(&self) -> bool {
        self.supported
    }

    pub fn state(&self) -> String {
        // A device that reads its UDC is bound while it waits for a cable: that is "unplugged".
        let waiting = self.cable_from_udc && !self.cable.is_computer();
        let state = match self.phase {
            Phase::Backoff { why, .. } => return format!("failed:{why}"),
            Phase::Up {
                configured: true, ..
            } => "connected",
            Phase::Down if self.cable == Cable::Dcp => "charger",
            Phase::Down if !self.cable.is_computer() => "unplugged",
            Phase::Down => "connecting",
            _ if waiting => "unplugged",
            _ => "connecting",
        };
        state.into()
    }

    /// The responder this connection runs.
    pub fn responder(&self) -> Option<i32> {
        match self.phase {
            Phase::Binding { responder, .. } | Phase::Up { responder, .. } => Some(responder),
            _ => None,
        }
    }

    pub fn configured(&self) -> bool {
        matches!(
            self.phase,
            Phase::Up {
                configured: true,
                ..
            }
        )
    }

    /// A connection is up or coming up (the module polls the UDC's state then).
    pub fn active(&self) -> bool {
        !matches!(self.phase, Phase::Down | Phase::Backoff { .. })
    }

    pub fn cable(&self) -> Cable {
        self.cable
    }

    /// The next time [`Self::tick`] has something to do.
    pub fn next_deadline(&self) -> Ms {
        match self.phase {
            Phase::Binding { at, .. } => at,
            Phase::Backoff { retry_at, .. } => retry_at,
            Phase::Down if self.cable_from_udc && self.may_start() => self.start_at,
            _ => NEVER,
        }
    }

    fn may_start(&self) -> bool {
        self.supported && self.ready && !self.asleep
    }

    fn evaluate(&mut self, now: Ms) {
        let due = if self.cable_from_udc {
            now >= self.start_at
        } else {
            self.cable.is_computer()
        };
        if due && self.may_start() && matches!(self.phase, Phase::Down) {
            self.phase = Phase::Starting;
            self.acts.push(Act::StartResponder);
        }
    }

    /// `told`: a connection that ends so counts as one, for Nano's serial.
    fn end(&mut self, told: bool) {
        // A bound gadget no host has seen (cable_from_udc) was no connection to anyone.
        let (up, seen) = match self.phase {
            Phase::Up { host_seen, .. } => (true, host_seen),
            _ => (false, false),
        };
        if up {
            self.acts.push(Act::Unbind);
        }
        if self.responder().is_some() {
            self.acts.push(Act::StopResponder);
            if told && (!self.cable_from_udc || seen) {
                self.acts.push(Act::BumpSerial);
            }
        }
        self.phase = Phase::Down;
    }

    fn fail(&mut self, why: &'static str, now: Ms) {
        self.end(false);
        self.failures += 1;
        self.phase = Phase::Backoff {
            retry_at: now + retry_delay(self.failures),
            why,
        };
    }
}
