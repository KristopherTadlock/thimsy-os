// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! VolatileStorage: tells the player that nothing is kept this boot. When the card's data partition is missing or does
//! not mount, even after a check, S00base mounts a tmpfs on /storage: Nano starts as on a new device, and every
//! setting, and every save an emulator keeps in internal storage, is gone at the next restart. Only the kernel log said
//! so.
//!
//! Once per boot the shared banner says it (the storage_volatile notice; battery.rs has the format). The notice is
//! written here, before the boot's first Nano starts, and waits: it is one of those the home shows though it finds them
//! at its first look (nanoprompt::shownAtStart), so a slow start, or a Nano that ends before that look, does not lose
//! it. With the data partition mounted the module does nothing.

use super::battery::write_notice;
use super::factory_reset::mount_type;
use crate::core::Ms;
use crate::core::module::{Context, Module};

pub fn make() -> Box<dyn Module> {
    Box::new(VolatileStorage)
}

pub const FIRST_FRAME_KEY: &str = "sys.thimsy.nano.first_frame";
/// Nano's kStorageVolatileKey (nano/NanoPrompt.h)
const NOTICE: &str = "storage_volatile";
/// The longest Nano shows a banner
const SHOWN: Ms = 10_000;

/// Whether S00base has put a tmpfs on /storage.
pub fn storage_is_tmpfs(ctx: &Context) -> bool {
    let mounts = ctx.sysfs().read_all("/proc/mounts").unwrap_or_default();
    mount_type(&mounts, b"/storage") == Some(b"tmpfs")
}

struct VolatileStorage;

impl Module for VolatileStorage {
    fn name(&self) -> &'static str {
        "VolatileStorage"
    }

    fn start(&mut self, ctx: &Context) -> bool {
        if !storage_is_tmpfs(ctx) {
            return true;
        }
        ctx.log("/storage is a tmpfs: nothing is kept this boot");
        // With Nano's first frame there, an earlier session of this boot has written it already.
        if !ctx.is_on(FIRST_FRAME_KEY) {
            write_notice(ctx, NOTICE, "", SHOWN);
        }
        true
    }
}
