// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! FactoryReset: System Settings > Restore Default Settings (FEATURE-GAPS S-13; DECISIONS.md CU-SESSION-SYS; owner
//! question OQ-RESET, answered with its recommendation by OA-83).
//!
//!   factory-reset   writes /storage/.factory-reset (durably) and reboots
//!
//! S00base, at the next boot and before any service reads a setting, erases the data partition's settings and state
//! (/storage/.config: Thimsy's settings, Wi-Fi networks, Bluetooth pairings, SSH, Nano's state, RetroArch's
//! configuration; and /storage/emulated/0, Android's internal storage) and keeps the games drive, as Android's reset
//! erases userdata and keeps the microSD card. The first-boot tree and the default settings are then made again
//! (S00base, S02props). The flag is removed last, so a power cut during the erase erases again at the next boot; it is
//! removed after one full pass even when a name could not be erased, and S00base drops an order it does not know, so no
//! order waits for a later boot (CU-FIRST-IMAGE-4).
//!
//! Refused while /storage is not the data partition (a tmpfs boot keeps nothing, so the flag would vanish and the reset
//! would quietly do nothing).

use std::fs::{self, File};
use std::os::unix::fs::symlink;

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::number::Pieces;
use thimsy_base::sys;

use crate::core::module::{Answer, Context, Declarations, Module, Request, ok, refuse};

pub fn make() -> Box<dyn Module> {
    Box::new(FactoryReset)
}

pub const FLAG: &str = "/storage/.factory-reset";
/// The flag's text: S00base's RESET_ORDER, then a newline. An earlier version's order ("1") is dropped, not carried
/// out.
pub const ORDER: &str = "erase-2";

/// The file system type that /proc/mounts gives for a mount point; None when it is not listed.
pub fn mount_type<'a>(mounts: &'a [u8], point: &[u8]) -> Option<&'a [u8]> {
    let kind = |line: &'a [u8]| {
        let mut fields = Pieces(line);
        fields.word()?;
        (fields.word()? == point).then(|| fields.word())?
    };
    // The last mount on a point is the one in use.
    mounts.rsplit(|c| *c == b'\n').find_map(kind)
}

/// Makes the flag, durably. A full data partition (nothing on it is reserved for root) has no room for a file's text,
/// and that is when a player may well want the reset: the flag is then a link whose target is the order, which ext4
/// keeps in the link itself. An error when neither works.
pub fn write_flag(path: &[u8]) -> Result<(), String> {
    let options = WriteOptions {
        mode: 0o600,
        ..WriteOptions::default()
    };
    let Err(why) = atomic_file::write(path, format!("{ORDER}\n").as_bytes(), &options) else {
        return Ok(());
    };
    let file = thimsy_base::path(path);
    // An order still there: it is given again.
    let _ = fs::remove_file(file);
    symlink(ORDER, file).map_err(|e| format!("{why}; link: {}", sys::strerror(sys::code(&e))))?;
    if let Some(folder) = file.parent() {
        // As atomic_file's: a failure only weakens the durability.
        let _ = File::open(folder).and_then(|folder| folder.sync_all());
    }
    Ok(())
}

struct FactoryReset;

impl Module for FactoryReset {
    fn name(&self) -> &'static str {
        "FactoryReset"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb("factory-reset");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        // S00base removes the flag before the session starts, whatever became of the order; one still here could not be
        // removed, or the user asked and this session was started again before the reboot. S00base decides at the next
        // boot.
        if ctx.sysfs().exists(FLAG) {
            ctx.log(format!(
                "{FLAG} is still there: S00base did not erase the settings"
            ));
            ctx.kmsg("factory reset still pending");
        }
        true
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        if !request.arg.is_empty() {
            return refuse("factory-reset takes no argument");
        }
        if let Some(mounts) = ctx.sysfs().read_all("/proc/mounts")
            && matches!(mount_type(&mounts, b"/storage"), None | Some(b"tmpfs"))
        {
            return refuse("the data partition is not mounted");
        }
        if let Err(why) = write_flag(&ctx.path(FLAG)) {
            ctx.log(format!("cannot write {FLAG}: {why}"));
            return refuse(why);
        }
        ctx.kmsg("factory reset requested: the settings are erased at the next boot");
        ctx.log("factory reset: flag written, rebooting");
        ctx.request("reboot");
        ok()
    }
}
