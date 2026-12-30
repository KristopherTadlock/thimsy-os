// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! SafeMode: Quick Menu > Power > Safe Mode on Linux (FEATURE-GAPS S-26; DECISIONS.md CU-SESSION-SYS). Android's safe
//! mode boots with third-party code turned off; Linux's sets aside what the user added to the image, for one boot:
//!
//!   reboot:safe   persist.thimsy.safe_mode_next=1, then the reboot
//!
//! At the next start the module moves the flag to sys.thimsy.safe_mode=1 (linux/docs/session.md, "Shared runtime keys")
//! and clears it, so safe mode lasts one boot. While that key is 1: SHADER-PKG's ShaderPreload puts no LD_PRELOAD in a
//! game's environment (no plane hook, so no global or user shaders), and EMU-DEFS' NanoEmuDefs loads only the image's
//! emulator definitions (no user definition folders, no ports). A respawned session keeps the run key it finds.
//! Cap::RebootSafeMode is the marker /usr/share/thimsy/features/safe-mode.

use crate::core::module::{Answer, Context, Declarations, Module, Request, ok, refuse};

pub fn make() -> Box<dyn Module> {
    Box::new(SafeMode)
}

pub const NEXT_KEY: &str = "persist.thimsy.safe_mode_next";
pub const KEY: &str = "sys.thimsy.safe_mode";

struct SafeMode;

impl Module for SafeMode {
    fn name(&self) -> &'static str {
        "SafeMode"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb("reboot:safe");
    }

    /// Modules start before Nano, so Nano and every game of this boot see the key from the start.
    fn start(&mut self, ctx: &Context) -> bool {
        let store = ctx.store();
        if !ctx.is_on(NEXT_KEY) {
            if ctx.is_on(KEY) {
                ctx.log("safe mode (this boot)"); // a respawned session
            }
            return true;
        }
        if store.set(KEY.as_bytes(), b"1").is_err() {
            ctx.log(format!(
                "cannot write {KEY}: this boot is not in safe mode"
            ));
            return true;
        }
        // Cleared after the run key is written: a failed clear repeats safe mode, never loses it.
        if store.set(NEXT_KEY.as_bytes(), b"").is_err() {
            ctx.log(format!("cannot clear {NEXT_KEY}"));
        }
        ctx.log("safe mode for this boot: no plane hook, no user shaders, no user emulator definitions or ports");
        ctx.kmsg("safe mode");
        true
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        if !request.arg.is_empty() {
            return refuse("reboot:safe takes no argument");
        }
        if let Err(why) = ctx.store().set(NEXT_KEY.as_bytes(), b"1") {
            return refuse(format!("cannot write {NEXT_KEY}: {why}"));
        }
        ctx.log("rebooting into safe mode");
        ctx.request("reboot");
        ok()
    }
}
