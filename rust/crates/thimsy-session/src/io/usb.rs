// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! USB file transfer's system side (core/usb_gadget.rs has the decisions; mtp_plan.md 3.3 and 4.2): the configfs
//! gadget, FunctionFS, the UDC, the slots' bind mounts, umtprd and its message queue.
//!
//!   - prepare: configfs mounted at /sys/kernel/config when it is not, then the gadget usb_gadget/thimsy (ids
//!     1d6b:0100, bcdUSB 0x0200, max_speed from device.json, strings manufacturer "Thimsy", product the device's model,
//!     serialnumber the hashed unit serial; configs/c.1 with MaxPower 500, bmAttributes 0xC0 and configuration "MTP";
//!     functions/ffs.mtp linked into c.1), FunctionFS ("mtp") mounted at /run/thimsy/usb/ffs, and the slots' folder
//!     /run/thimsy/mtp: a 64 KiB tmpfs with the sixteen slot folders, remounted read-only (an empty slot refuses every
//!     write, EROFS) and made shared, so the binds made in it later reach the responder's namespace (a slave, as
//!     Nano's). Nothing is bound to the UDC here.
//!   - bind and unbind write the gadget's UDC file: the UDC's name, or "" (an empty write unbinds). The kernel answers
//!     EBUSY while umtprd has not written its descriptors yet.
//!   - The slots: a slot's drive is mounted from its /storage path onto the slot's folder as well (io/launch_views.rs
//!     bind_following; [`slot_mount_flags`], read-only for a read-only drive) and detached lazily (MNT_DETACH: the
//!     drive may already be gone). Binds exist only while a connection does (CU-W40-D8-3).
//!   - The responder: umtprd.conf written, any old /umtprd queue removed (mq_unlink: a queue left by a crashed
//!     responder would replay its messages, and one made by root before the responder could refuse it), then umtprd
//!     started in its own process group, in the eMMC jail Nano gets (Context::launch_jail: the eMMC masked,
//!     /sys/class/typec and /sys/kernel/config hidden), with its output in /run/thimsy/log/umtprd.log and its pid in
//!     /run/thimsy/usb/umtprd.pid. It runs as nano (1000:1000, no other group, no_new_privs: core/usb_gadget.rs
//!     RUN_AS_NANO), as Nano does since OA-27's switch, and FunctionFS is mounted for that user (ffs_mount_data). stop
//!     sends SIGTERM to its group (umtprd sets no handler: it ends at once).
//!   - send opens the queue write-only and non-blocking, never O_CREAT (a queue made by the session would be root's),
//!     and sends the text and its NUL, as `umtprd -cmd:` does.
//!   - A session that restarts: live_connection finds a connection a session before left whole (the gadget's UDC file
//!     names the UDC and the pid file a live umtprd), which the module adopts (watch_exit: a pidfd for its end;
//!     read_kept: what its slots held, /run/thimsy/usb/slots, kept with write_kept after each change). Anything less is
//!     a leftover: clear_leftover unbinds the UDC, sends SIGTERM to a live umtprd the pid file names, detaches the
//!     slots and removes the kept file (W40-D8d, mtp_plan.md 4.2).
//!   - write_out: a child the session does not wait for writes out what the kernel still holds of a drive's files
//!     ([`write_out_drive`]). It opens the drive's block device, never a folder of the drive, so an eject's plain
//!     umount does not find the drive busy; an umount meanwhile waits only for what it would write itself, and returns
//!     when all of it is written.
//!   - An eject: release_slot unmounts the slot's bind with a plain umount (no MNT_DETACH), so it fails with EBUSY
//!     while the responder has a file of the drive open; the module retries it with pause between tries.
//!
//! On fake hardware (--fake-hw) configfs, FunctionFS and the tmpfs are folders under the root, the binds and the
//! queue's messages are lines in <root>/run/fake-hw/usb.log, mq_unlink is skipped, the responder is the tool
//! directory's umtprd (no jail), and the UDC file is a plain file. A slot's release is busy while
//! <root>/run/fake-hw/usb-busy exists, and pause does not sleep. A write-out is a line too, and its child ends at once.

use std::fs::{self, File, OpenOptions};
use std::io::{self, Write};
use std::os::fd::OwnedFd;
use std::os::unix::fs::{FileTypeExt, MetadataExt, OpenOptionsExt, symlink};
use std::rc::Rc;
use std::time::Duration;

use thimsy_base::atomic_file::{self, WriteOptions, make_dirs};
use thimsy_base::process::{self, SIGTERM};
use thimsy_base::sys::{
    EAGAIN, EBUSY, EINVAL, EIO, ENOENT, O_NONBLOCK, c_string, code, effective_ids, strerror,
};
use thimsy_base::users::{GID_NANO, UID_NANO};
use thimsy_base::{path as as_path, show};

use super::launch_views::{RealViewSys, bind_following};
use super::privileges::drop_privileges;
use super::proc::{SpawnSpec, Start, alive, cmdline, last_log_line, read_pid_file, run_wait};
use super::run_paths::{read_regular_in, trusted_dir};
use super::sys::{
    self, MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_NOSYMFOLLOW, MS_RDONLY, MS_REMOUNT, MS_SHARED,
};
use crate::core::Ms;
use crate::core::bytes::{contains, parent};
use crate::core::module::Context;
use crate::core::nano_jail::{RealJailOps, apply_jail};
use crate::core::usb_gadget::*;

pub const FAKE_LOG: &str = "/run/fake-hw/usb.log";
pub const FAKE_BUSY: &str = "/run/fake-hw/usb-busy";

const STRICT: u64 = MS_NOSUID | MS_NODEV | MS_NOEXEC;
const SLOTS_OPTIONS: &str = "size=64k,mode=0755";
/// What a tool on the loop is waited for at most; ip answers in milliseconds.
const TOOL_MS: i64 = 1000;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SendResult {
    Ok,
    Again,
    Error,
}

/// What an eject's unmount of a slot came to.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ReleaseResult {
    Ok,
    /// The responder has a file of the drive open.
    Busy,
    Error,
}

/// The mount(2) flags of a slot's bind. The bind's remount replaces every flag it took from the drive's own mount but
/// the atime ones, so these say again what core/volume_policy.rs's mount_options gives a drive: nosuid, nodev, noexec
/// and nosymfollow (a link on an ext4 card leads umtprd nowhere, ROOT-ORDERS-2).
pub fn slot_mount_flags(read_only: bool) -> u64 {
    STRICT | MS_NOSYMFOLLOW | if read_only { MS_RDONLY } else { 0 }
}

/// Whether the folder `bind` is on the same filesystem as the folder `source` (their device number), which it was bound
/// from. True when `source` cannot be looked at: there is nothing better to bind then.
pub fn bind_is_of(bind: &[u8], source: &[u8]) -> bool {
    let device = |path| fs::metadata(as_path(path)).map(|m| m.dev()).ok();
    device(source).is_none_or(|source| device(bind) == Some(source))
}

/// Writes out what the filesystem on the block device `dev` (/dev/<name>) still holds in memory, and what the drive
/// holds in its own cache. Waits for it: a slow card can take a minute. An error when `dev` is no block device or the
/// kernel says it failed (the drive was pulled).
pub fn write_out_drive(dev: &[u8]) -> Result<(), String> {
    // O_NONBLOCK: a name that is no drive is never waited on.
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(O_NONBLOCK)
        .open(as_path(dev))
        .map_err(|e| at(dev, &e))?;
    if !file
        .metadata()
        .is_ok_and(|m| m.file_type().is_block_device())
    {
        return Err(format!("{} is not a block device", show(dev)));
    }
    // BLKFLSBUF writes out the filesystem mounted from the device, as syncfs(2) does, but syncfs needs a file of the
    // drive open, and that makes an eject's umount fail. fsync then has the drive empty its own cache.
    sys::write_out_device(&file)
        .and_then(|()| file.sync_all())
        .map_err(|e| at(dev, &e))
}

pub trait UsbIo {
    /// Whether /sys/class/udc/<udc> exists.
    fn udc_exists(&self, ctx: &Context, udc: &str) -> bool;
    /// The gadget, FunctionFS and the slots' folder (above). Idempotent. `debug` (parity-14): also link ncm.usb0 beside
    /// ffs.mtp, with the composite product id and the "MTP + Debug" configuration; without it, the link is removed
    /// again.
    fn prepare(
        &mut self,
        ctx: &Context,
        gadget: &Gadget,
        model: &[u8],
        serial: &str,
        debug: bool,
    ) -> Result<(), String>;
    /// The debug link (parity-14): the NCM function's network device (its configfs ifname, usb0 when unreadable) up at
    /// DEBUG_ADDRESS with BusyBox udhcpd serving the one computer, or down again. Idempotent. Each ip call is waited on
    /// for at most a second.
    fn debug_link(&mut self, ctx: &Context, up: bool);
    /// With an adopted connection: takes over the debug link a session before left up (its udhcpd, by the pid file), so
    /// it is not started twice and debug_link(false) ends it. Whether there was one.
    fn adopt_debug_link(&mut self, ctx: &Context) -> bool;
    /// /sys/class/udc/<udc>/state (empty when unreadable).
    fn udc_state(&self, ctx: &Context, udc: &str) -> Vec<u8>;
    /// The text of the extcon state file that has a USB device-side line (extcon_cable), empty if none.
    fn extcon_state(&self, ctx: &Context) -> Vec<u8>;
    /// The unit's serial (UNIT_SERIAL_NAME in UNIT_SERIAL_DIR, else DEVICE_TREE_SERIAL), empty if none.
    fn unit_serial(&self, ctx: &Context) -> Vec<u8>;

    fn bind(&mut self, ctx: &Context, udc: &str) -> BindResult;
    fn unbind(&mut self, ctx: &Context);

    fn bind_slot(&mut self, ctx: &Context, slot: usize, fill: &SlotFill) -> Result<(), String>;
    fn unbind_slot(&mut self, ctx: &Context, slot: usize);
    /// Whether the slot's bind still shows the drive mounted at `path` (/storage/<id>). False when the card was pulled
    /// and put in again: the bind keeps the old filesystem, whose device is gone, and the card's new mount has another
    /// device number while it does.
    fn slot_is_current(&self, ctx: &Context, slot: usize, path: &[u8]) -> bool;
    /// An eject's plain unmount of the slot (above); Ok when nothing is mounted there.
    fn release_slot(&mut self, ctx: &Context, slot: usize) -> ReleaseResult;
    fn pause(&mut self, ctx: &Context, time: Ms);
    /// Starts [`write_out_drive`] in a child (above), which ends with 0 when that went well. Its pid.
    fn write_out(&mut self, ctx: &Context, dev: &[u8], start: Start) -> Option<i32>;

    /// Writes `conf`, removes the old queue, starts umtprd. Its pid. The kernel's limit on a queue's length is raised
    /// for it first (QUEUE_MAX_SYSCTL).
    fn start_responder(&mut self, ctx: &Context, conf: &[u8], start: Start) -> Option<i32>;
    fn stop_responder(&mut self, ctx: &Context, pid: i32);
    /// The last line of the responder's log, empty when there is none: why it ended by itself.
    fn responder_last_line(&self, ctx: &Context) -> Vec<u8>;
    fn send(&mut self, ctx: &Context, text: &str) -> SendResult;

    /// At start: a connection a session before left whole, its umtprd's pid.
    fn live_connection(&self, ctx: &Context, udc: &str) -> Option<i32>;
    /// A descriptor that becomes readable when the process ends (a pidfd).
    fn watch_exit(&mut self, pid: i32) -> Option<OwnedFd>;
    fn read_kept(&self, ctx: &Context) -> Vec<u8>;
    /// An empty text removes the file.
    fn write_kept(&mut self, ctx: &Context, text: &[u8]);
    /// At start: what a session before left (above).
    fn clear_leftover(&mut self, ctx: &Context);
}

/// The device's, or with Context::fake_hw the fake hardware's.
#[derive(Default)]
pub struct SystemUsbIo {
    /// The NCM network device the debug link is on, while it is up
    debug_link: Option<String>,
    udhcpd: Option<i32>,
}

/// "<path>: <why>"
fn at(path: &[u8], error: &io::Error) -> String {
    format!("{}: {}", show(path), strerror(code(error)))
}

/// Makes the file when it is not there (configfs has them all); one write.
fn write_text(path: &[u8], value: &[u8]) -> Result<(), String> {
    let write = |mut file: File| match file.write(value)? {
        n if n == value.len() => Ok(()),
        _ => Err(io::Error::from_raw_os_error(EIO)),
    };
    let mut options = OpenOptions::new();
    options.write(true).create(true).truncate(true).mode(0o644);
    options
        .open(as_path(path))
        .and_then(write)
        .map_err(|e| at(path, &e))
}

fn make_folder(path: &[u8]) -> Result<(), String> {
    make_dirs(path, 0o755).map_err(|e| at(path, &e))
}

fn exists(path: &[u8]) -> bool {
    fs::metadata(as_path(path)).is_ok()
}

fn remove_file(path: &[u8]) {
    let _ = fs::remove_file(as_path(path));
}

fn is_mount_point(path: &[u8]) -> bool {
    let device = |path: &[u8]| fs::metadata(as_path(path)).map(|m| m.dev());
    match (device(path), device(&[path, b"/.."].concat())) {
        (Ok(here), Ok(above)) => here != above,
        _ => false,
    }
}

/// Links a function into the configuration, unless it is.
fn link_function(function: &[u8], link: &[u8]) -> Result<(), String> {
    make_folder(function)?;
    if fs::symlink_metadata(as_path(link)).is_ok() {
        return Ok(());
    }
    symlink(as_path(function), as_path(link)).map_err(|e| at(link, &e))
}

/// Written beside the target and renamed over it, without an fsync: /run is memory.
fn write_run_file(path: &[u8], text: &[u8]) -> bool {
    let options = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    make_folder(parent(path)).is_ok() && atomic_file::write(path, text, &options).is_ok()
}

fn gadget_file(ctx: &Context, name: &str) -> Vec<u8> {
    ctx.path(format!("{GADGET_DIR}{name}"))
}

/// A line in the fake hardware's log.
fn fake_log(ctx: &Context, line: &str) -> Result<(), String> {
    let path = ctx.path(FAKE_LOG);
    let _ = make_folder(parent(&path));
    let file = OpenOptions::new()
        .append(true)
        .create(true)
        .open(as_path(&path));
    file.and_then(|mut file| file.write_all(format!("{line}\n").as_bytes()))
        .map_err(|e| at(&path, &e))
}

/// The run folder (the config umtprd reads, the pid file, FunctionFS's mount point) is in /run/thimsy, where Nano's
/// user can make a name: only a folder that is root's alone is used, never one nano made first or a link
/// (io/run_paths.rs). The fake hardware's root is the test's.
fn run_dir_is_ours(ctx: &Context, make: bool) -> Result<(), String> {
    if ctx.fake_hw() {
        return Ok(());
    }
    let dir = ctx.path(RUN_DIR);
    if make {
        make_dirs(parent(&dir), 0o755).map_err(|e| at(&dir, &e))?;
    }
    trusted_dir(&dir, make)
}

/// A live process that the pid file names, whose command line has `program` in it. A pid file in a folder nano made
/// names nothing of the session's.
fn running(ctx: &Context, pid_file: &str, program: &[u8]) -> Option<i32> {
    run_dir_is_ours(ctx, false).ok()?;
    let pid = read_pid_file(&ctx.path(pid_file));
    let runs = pid > 0 && alive(pid);
    (runs && contains(&cmdline(pid, b""), program)).then_some(pid)
}

/// The published serial (UNIT_SERIAL_DIR is /run/thimsy, where Nano's user can make a name): read only when it is a
/// regular file of the session's own user. A link or a FIFO is never opened through or waited on (read_regular_in), and
/// a file nano planted is not this unit's serial. /run/thimsy's sticky bit keeps a file that passed the owner test in
/// place for the read.
fn published_serial(ctx: &Context) -> Option<Vec<u8>> {
    let dir = ctx.path(UNIT_SERIAL_DIR);
    let path = [&dir[..], b"/", UNIT_SERIAL_NAME.as_bytes()].concat();
    let about = fs::symlink_metadata(as_path(&path)).ok()?;
    let read = if about.is_file() && about.uid() == effective_ids().0 {
        read_regular_in(&dir, UNIT_SERIAL_NAME.as_bytes(), UNIT_SERIAL_MAX)
    } else {
        let path = show(&path);
        Err(format!("{path} is not the session's own regular file"))
    };
    read.inspect_err(|why| ctx.log(format!("unit serial not read: {why}")))
        .ok()
}

fn mount_configfs(ctx: &Context) -> Result<(), String> {
    let root = ctx.path(format!("{CONFIGFS}/usb_gadget"));
    if exists(&root) {
        return Ok(());
    }
    if ctx.fake_hw() {
        return make_folder(&root);
    }
    match sys::mount_at(b"none", &ctx.path(CONFIGFS), "configfs", STRICT, "") {
        Err(e) if code(&e) != EBUSY => {
            return Err(format!("mount configfs: {}", strerror(code(&e))));
        }
        _ => {}
    }
    if exists(&root) {
        Ok(())
    } else {
        Err("configfs has no usb_gadget (CONFIG_USB_CONFIGFS)".into())
    }
}

fn mount_ffs(ctx: &Context) -> Result<(), String> {
    let dir = ctx.path(FFS_DIR);
    make_folder(&dir)?;
    if ctx.fake_hw() || is_mount_point(&dir) {
        return Ok(());
    }
    // For the responder's user: a nano umtprd must open ep0 and the endpoints.
    let data = ffs_mount_data(RUN_AS_NANO, UID_NANO, GID_NANO);
    sys::mount_at(FFS_NAME.as_bytes(), &dir, "functionfs", STRICT, &data)
        .map_err(|e| format!("mount functionfs: {}", strerror(code(&e))))
}

/// Under /run/thimsy, as the run folder: the tmpfs is mounted, and the slots are made, only on a folder that is the
/// session's alone, never on a link or on one nano made first (io/run_paths.rs). The session's own tmpfs from a run
/// before this one passes the same test.
fn make_slot_root(ctx: &Context) -> Result<(), String> {
    let root = ctx.path(SLOT_ROOT);
    make_dirs(parent(&root), 0o755).map_err(|e| at(&root, &e))?;
    trusted_dir(&root, true)?;
    let make_slots = || {
        let mut slots = (0..SLOT_COUNT).map(|slot| ctx.path(slot_path(slot)));
        slots.try_for_each(|slot| make_folder(&slot))
    };
    if ctx.fake_hw() {
        let _ = make_slots();
        return Ok(());
    }
    if is_mount_point(&root) {
        return Ok(());
    }
    let why = |what: &str, e: io::Error| format!("{what}: {}", strerror(code(&e)));
    sys::mount_at(b"tmpfs", &root, "tmpfs", STRICT, SLOTS_OPTIONS)
        .map_err(|e| why("mount the slots' tmpfs", e))?;
    make_slots()?;
    let closed = MS_REMOUNT | STRICT | MS_RDONLY;
    sys::mount_at(b"", &root, "", closed, SLOTS_OPTIONS)
        .and_then(|()| sys::mount_at(b"", &root, "", MS_SHARED, ""))
        .map_err(|e| why("make the slots' tmpfs read-only and shared", e))
}

/// The NCM function's network device: the kernel names it usb%d when the function binds and reports the name in
/// functions/ncm.<instance>/ifname. The instance name is not the device's name: a USB Ethernet adapter in the host
/// socket whose driver also uses usb%d (cdc_ether, rndis_host) may hold usb0 already. NCM_NAME when the file cannot be
/// read.
fn ncm_interface(ctx: &Context) -> String {
    let file = gadget_file(ctx, &format!("/functions/ncm.{NCM_NAME}/ifname"));
    let text = atomic_file::read(&file).unwrap_or_default();
    let blank = |c: &u8| matches!(c, b' ' | b'\t' | b'\r' | b'\n');
    let name = text.split(blank).next().unwrap_or_default();
    // A network device name: at most 15 characters, no '/', nothing that is not printable.
    let good = |c: &u8| c.is_ascii_graphic() && *c != b'/';
    match std::str::from_utf8(name) {
        Ok(name) if (1..=15).contains(&name.len()) && name.bytes().all(|c| good(&c)) => name.into(),
        _ => NCM_NAME.into(),
    }
}

/// The sysctl holds for the whole image, and only umtprd uses a message queue on it.
fn allow_queue_length(ctx: &Context) {
    let Some(now) = ctx.sysfs().read_int(QUEUE_MAX_SYSCTL) else {
        if !ctx.fake_hw() {
            ctx.log(format!("cannot read {QUEUE_MAX_SYSCTL}"));
        }
        return;
    };
    if now < QUEUE_MESSAGES
        && let Err(why) = ctx
            .sysfs()
            .write(QUEUE_MAX_SYSCTL, QUEUE_MESSAGES.to_string())
    {
        ctx.log(format!("cannot raise {QUEUE_MAX_SYSCTL}: {why}"));
    }
}

/// The queue's name as C has it.
const QUEUE: &std::ffi::CStr = c"/umtprd";

impl SystemUsbIo {
    fn run_ip(&self, ctx: &Context, args: &[&str]) -> i32 {
        let args = args.iter().map(|a| a.as_bytes().to_vec());
        let argv = [ctx.tool("ip")].into_iter().chain(args);
        run_wait(&SpawnSpec::new(argv), TOOL_MS).0
    }

    /// The fixed address on the cable's /30, then udhcpd serving the one computer.
    fn debug_link_up(&mut self, ctx: &Context, interface: &str) {
        // EEXIST on a link that stayed up is fine.
        self.run_ip(ctx, &["addr", "add", DEBUG_ADDRESS, "dev", interface]);
        if self.run_ip(ctx, &["link", "set", interface, "up"]) != 0 {
            ctx.log(format!("cannot bring {interface} up"));
        }
        let conf = ctx.path(UDHCPD_CONF);
        let written = make_folder(&ctx.path(RUN_DIR))
            .and_then(|()| write_text(&conf, render_udhcpd_conf(interface).as_bytes()));
        if let Err(why) = written {
            ctx.log(format!("cannot write udhcpd.conf: {why}"));
            return;
        }
        self.udhcpd = ctx.spawn(SpawnSpec {
            log_file: ctx.path("/run/thimsy/log/udhcpd.log"),
            ..SpawnSpec::new([ctx.tool("udhcpd"), b"-f".to_vec(), conf])
        });
        let Some(pid) = self.udhcpd else {
            ctx.log("cannot start udhcpd for the debug link");
            return;
        };
        // For the session after this one (adopt_debug_link).
        if let Err(why) = write_text(&ctx.path(UDHCPD_PID), format!("{pid}\n").as_bytes()) {
            ctx.log(why);
        }
    }

    fn debug_link_down(&mut self, ctx: &Context, interface: &str) {
        if let Some(pid) = self.udhcpd.take() {
            let _ = process::send_signal(-pid, SIGTERM);
        }
        remove_file(&ctx.path(UDHCPD_PID));
        self.run_ip(ctx, &["link", "set", interface, "down"]);
    }
}

impl UsbIo for SystemUsbIo {
    fn udc_exists(&self, ctx: &Context, udc: &str) -> bool {
        ctx.sysfs().exists(format!("/sys/class/udc/{udc}"))
    }

    fn prepare(
        &mut self,
        ctx: &Context,
        gadget: &Gadget,
        model: &[u8],
        serial: &str,
        debug: bool,
    ) -> Result<(), String> {
        let plan = gadget_plan(debug);
        run_dir_is_ours(ctx, true)?;
        mount_configfs(ctx)?;
        make_folder(&gadget_file(ctx, ""))?;
        let write = |name: &str, value: &[u8]| write_text(&gadget_file(ctx, name), value);
        let number = |name: &str, value: u16| write(name, format!("0x{value:04x}").as_bytes());
        number("/idVendor", VENDOR_ID)?;
        number("/idProduct", plan.product_id)?;
        number("/bcdUSB", 0x0200)?;
        number("/bcdDevice", 0x0100)?;
        make_folder(&gadget_file(ctx, "/strings/0x409"))?;
        write("/strings/0x409/manufacturer", MANUFACTURER.as_bytes())?;
        let product = if model.is_empty() {
            FALLBACK_NAME.as_bytes()
        } else {
            model
        };
        write("/strings/0x409/product", product)?;
        make_folder(&gadget_file(ctx, "/configs/c.1/strings/0x409"))?;
        write("/configs/c.1/MaxPower", b"500")?;
        write("/configs/c.1/bmAttributes", b"0xc0")?;
        let configuration = plan.configuration.as_bytes();
        write("/configs/c.1/strings/0x409/configuration", configuration)?;
        // Misc/IAD while composite (Windows binds NCM beside MTP by it), 0 otherwise.
        let names = ["/bDeviceClass", "/bDeviceSubClass", "/bDeviceProtocol"];
        for (name, value) in names.iter().zip(plan.device_class) {
            write(name, format!("0x{value:02x}").as_bytes())?;
        }
        if !serial.is_empty() {
            let _ = write("/strings/0x409/serialnumber", serial.as_bytes());
        }
        // Older kernels have no max_speed attribute; the controller's own limit then holds.
        if let Err(why) = write("/max_speed", gadget.max_speed.as_bytes()) {
            ctx.log(format!("max_speed not set: {why}"));
        }
        let function = |name: &str| gadget_file(ctx, &format!("/functions/{name}"));
        let link = |name: &str| gadget_file(ctx, &format!("/configs/c.1/{name}"));
        let mtp = format!("ffs.{FFS_NAME}");
        link_function(&function(&mtp), &link(&mtp))?;
        // USB Debugging's NCM function beside MTP (parity-14), linked only while it is on.
        let ncm = format!("ncm.{NCM_NAME}");
        if debug {
            link_function(&function(&ncm), &link(&ncm))?;
        } else {
            remove_file(&link(&ncm));
        }
        mount_ffs(ctx)?;
        make_slot_root(ctx)
    }

    fn debug_link(&mut self, ctx: &Context, up: bool) {
        if up == self.debug_link.is_some() {
            return;
        }
        let interface = self.debug_link.take().unwrap_or_else(|| ncm_interface(ctx));
        if ctx.fake_hw() {
            let _ = fake_log(
                ctx,
                &if up {
                    format!("debuglink up {interface} {DEBUG_ADDRESS} udhcpd {DEBUG_PEER}")
                } else {
                    format!("debuglink down {interface}")
                },
            );
        } else if up {
            self.debug_link_up(ctx, &interface);
        } else {
            self.debug_link_down(ctx, &interface);
        }
        self.debug_link = up.then_some(interface);
    }

    fn adopt_debug_link(&mut self, ctx: &Context) -> bool {
        if ctx.fake_hw() || self.debug_link.is_some() {
            return false;
        }
        let Some(pid) = running(ctx, UDHCPD_PID, b"udhcpd") else {
            return false;
        };
        self.udhcpd = Some(pid);
        self.debug_link = Some(ncm_interface(ctx));
        true
    }

    fn udc_state(&self, ctx: &Context, udc: &str) -> Vec<u8> {
        let state = ctx.sysfs().read_line(format!("/sys/class/udc/{udc}/state"));
        state.unwrap_or_default()
    }

    fn extcon_state(&self, ctx: &Context) -> Vec<u8> {
        const CLASS: &[u8] = b"/sys/class/extcon";
        let sysfs = ctx.sysfs();
        let state = |name: &Vec<u8>| sysfs.read_all([CLASS, b"/", name, b"/state"].concat());
        let states: Vec<_> = sysfs.list(CLASS).iter().filter_map(state).collect();
        pick_extcon(&states).to_vec()
    }

    fn unit_serial(&self, ctx: &Context) -> Vec<u8> {
        published_serial(ctx)
            .filter(|serial| !serial.is_empty())
            .or_else(|| ctx.sysfs().read_all(DEVICE_TREE_SERIAL))
            .unwrap_or_default()
    }

    fn bind(&mut self, ctx: &Context, udc: &str) -> BindResult {
        let fake = ctx.fake_hw();
        let file = OpenOptions::new()
            .write(true)
            .create(fake)
            .truncate(fake)
            .open(as_path(&gadget_file(ctx, "/UDC")));
        let mut file = match file {
            Ok(file) => file,
            Err(e) => {
                let why = strerror(code(&e));
                ctx.log(format!("cannot open the gadget's UDC: {why}"));
                return BindResult::Error;
            }
        };
        let error = match file.write(udc.as_bytes()) {
            Ok(n) if n == udc.len() => return BindResult::Ok,
            Ok(_) => EIO,
            Err(e) if code(&e) == EBUSY => return BindResult::Busy,
            Err(e) => code(&e),
        };
        ctx.log(format!("cannot bind {udc}: {}", strerror(error)));
        BindResult::Error
    }

    fn unbind(&mut self, ctx: &Context) {
        let bound = ctx.sysfs().read_line(format!("{GADGET_DIR}/UDC"));
        if bound.is_none_or(|udc| udc.is_empty()) {
            return;
        }
        // configfs takes "" (a newline alone) as unbind.
        let nothing: &[u8] = if ctx.fake_hw() { b"" } else { b"\n" };
        if let Err(why) = write_text(&gadget_file(ctx, "/UDC"), nothing) {
            ctx.log(format!("cannot unbind: {why}"));
        }
    }

    fn bind_slot(&mut self, ctx: &Context, slot: usize, fill: &SlotFill) -> Result<(), String> {
        let (path, to) = (show(&fill.path), slot_path(slot));
        if ctx.fake_hw() {
            let access = if fill.read_only { "ro" } else { "rw" };
            return fake_log(ctx, &format!("bind {path} {to} {access}"));
        }
        let to = ctx.path(to);
        // With the swap folder's cover, which goes from here when it goes from the drive (the Swap module takes it off
        // before an eject), and never the other way.
        bind_following(
            &RealViewSys,
            &fill.path,
            &to,
            slot_mount_flags(fill.read_only),
        )
        .map_err(|e| format!("bind {path} on {}", at(&to, &e)))
    }

    fn unbind_slot(&mut self, ctx: &Context, slot: usize) {
        if ctx.fake_hw() {
            let _ = fake_log(ctx, &format!("unbind {}", slot_path(slot)));
            return;
        }
        let to = ctx.path(slot_path(slot));
        // Not a mount point, or no such folder (a gadget that could not be made has none): nothing to detach.
        if let Err(e) = sys::unmount(&to, true)
            && !matches!(code(&e), EINVAL | ENOENT)
        {
            ctx.log(format!("cannot detach {}", at(&to, &e)));
        }
    }

    fn slot_is_current(&self, ctx: &Context, slot: usize, path: &[u8]) -> bool {
        ctx.fake_hw() || bind_is_of(&ctx.path(slot_path(slot)), &ctx.path(path))
    }

    fn release_slot(&mut self, ctx: &Context, slot: usize) -> ReleaseResult {
        if ctx.fake_hw() {
            if exists(&ctx.path(FAKE_BUSY)) {
                return ReleaseResult::Busy;
            }
            let logged = fake_log(ctx, &format!("release {}", slot_path(slot)));
            return logged.map_or(ReleaseResult::Error, |()| ReleaseResult::Ok);
        }
        let to = ctx.path(slot_path(slot));
        match sys::unmount(&to, false) {
            Err(e) if code(&e) == EBUSY => ReleaseResult::Busy,
            Err(e) if code(&e) != EINVAL => {
                ctx.log(format!("cannot unmount {}", at(&to, &e)));
                ReleaseResult::Error
            }
            _ => ReleaseResult::Ok,
        }
    }

    fn pause(&mut self, ctx: &Context, time: Ms) {
        if !ctx.fake_hw() {
            std::thread::sleep(Duration::from_millis(time.try_into().unwrap_or(0)));
        }
    }

    fn write_out(&mut self, ctx: &Context, dev: &[u8], start: Start) -> Option<i32> {
        let fake = ctx.fake_hw();
        if fake {
            let _ = fake_log(ctx, &format!("writeout {}", show(dev)));
        }
        let path = ctx.path(dev);
        let work = move || match write_out_drive(&path) {
            Err(why) if !fake => {
                eprintln!("write-out: {why}");
                1
            }
            _ => 0,
        };
        start(SpawnSpec {
            ioprio_idle: true,
            ..SpawnSpec::of_work([b"thimsy-write-out", dev], work)
        })
    }

    fn start_responder(&mut self, ctx: &Context, conf: &[u8], start: Start) -> Option<i32> {
        let conf_path = ctx.path(CONF_FILE);
        if !write_run_file(&conf_path, conf) {
            ctx.log(format!("cannot write {}", show(&conf_path)));
            return None;
        }
        if !ctx.fake_hw()
            && let Err(e) = sys::remove_queue(QUEUE)
            && code(&e) != ENOENT
        {
            let why = strerror(code(&e));
            ctx.log(format!("cannot remove the old queue: {why}"));
        }
        allow_queue_length(ctx);
        let _ = make_folder(&ctx.path("/run/thimsy/log"));
        let mut spec = SpawnSpec::new([ctx.tool(RESPONDER_PATH), b"-conf".to_vec(), conf_path]);
        spec.log_file = ctx.path(LOG_FILE);
        if !ctx.fake_hw() {
            let (mask, dirs) = ctx.launch_jail();
            // The jail as root, then Nano's user with no other group and no_new_privs (io/privileges.rs; RUN_AS_NANO's
            // comment says why). The log is already open.
            spec.pre_exec = Some(Rc::new(move || {
                let dirs: Vec<_> = dirs.iter().map(|dir| show(dir)).collect();
                let dirs: Vec<_> = dirs.iter().map(|dir| &**dir).collect();
                apply_jail(&RealJailOps, &mask, &dirs)?;
                match RUN_AS_NANO {
                    true => drop_privileges(Some((UID_NANO, GID_NANO))),
                    false => Ok(()),
                }
            }));
        }
        let pid = start(spec)?;
        if let Err(why) = write_text(&ctx.path(PID_FILE), format!("{pid}\n").as_bytes()) {
            ctx.log(why);
        }
        Some(pid)
    }

    fn stop_responder(&mut self, ctx: &Context, pid: i32) {
        // 0 would be this process's own group.
        if !ctx.fake_hw() && pid > 0 {
            let _ = process::send_signal(-pid, SIGTERM);
        }
        remove_file(&ctx.path(PID_FILE));
    }

    fn responder_last_line(&self, ctx: &Context) -> Vec<u8> {
        last_log_line(&ctx.path(LOG_FILE))
    }

    fn send(&mut self, ctx: &Context, text: &str) -> SendResult {
        if ctx.fake_hw() {
            let logged = fake_log(ctx, &format!("mq {text}"));
            return logged.map_or(SendResult::Error, |()| SendResult::Ok);
        }
        let queue = match sys::open_queue(QUEUE) {
            Ok(queue) => queue,
            // Not made yet: the responder makes it at its start.
            Err(e) if code(&e) == ENOENT => return SendResult::Again,
            Err(e) => {
                let why = strerror(code(&e));
                ctx.log(format!("cannot open the responder's queue: {why}"));
                return SendResult::Error;
            }
        };
        let sent = c_string(text.as_bytes()).and_then(|text| sys::send_to_queue(&queue, &text));
        match sent {
            Ok(()) => SendResult::Ok,
            Err(e) if code(&e) == EAGAIN => SendResult::Again,
            Err(e) => {
                ctx.log(format!("cannot send {}", at(text.as_bytes(), &e)));
                SendResult::Error
            }
        }
    }

    fn live_connection(&self, ctx: &Context, udc: &str) -> Option<i32> {
        let bound = ctx.sysfs().read_line(format!("{GADGET_DIR}/UDC"))?;
        (bound == udc.as_bytes()).then(|| running(ctx, PID_FILE, b"umtprd"))?
    }

    fn watch_exit(&mut self, pid: i32) -> Option<OwnedFd> {
        process::open_pidfd(pid).ok()
    }

    fn read_kept(&self, ctx: &Context) -> Vec<u8> {
        atomic_file::read(&ctx.path(KEPT_FILE)).unwrap_or_default()
    }

    fn write_kept(&mut self, ctx: &Context, text: &[u8]) {
        let path = ctx.path(KEPT_FILE);
        if text.is_empty() {
            remove_file(&path);
        } else if !write_run_file(&path, text) {
            ctx.log(format!("cannot write {}", show(&path)));
        }
    }

    fn clear_leftover(&mut self, ctx: &Context) {
        self.unbind(ctx);
        if let Some(pid) = running(ctx, PID_FILE, b"umtprd") {
            ctx.log(format!("stopping the umtprd a session before left ({pid})"));
            if !ctx.fake_hw() {
                let _ = process::send_signal(-pid, SIGTERM);
            }
        }
        if self.adopt_debug_link(ctx) {
            self.debug_link(ctx, false);
        }
        remove_file(&ctx.path(PID_FILE));
        remove_file(&ctx.path(KEPT_FILE));
        if !ctx.fake_hw() {
            for slot in 0..SLOT_COUNT {
                self.unbind_slot(ctx, slot);
            }
        }
    }
}
