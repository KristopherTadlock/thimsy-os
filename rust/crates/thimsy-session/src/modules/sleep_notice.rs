// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! SleepNotice: tells the player what a deep sleep that did not wake leaves behind. The device was dark until Power was
//! held, and from this start on it sleeps in s2idle (io/deep_sleep_guard.rs), which uses more battery. Only session.log
//! said so.
//!
//! The session sets sys.thimsy.power.deep_failed to "1" at the start that turns deep off, before the modules start; the
//! banner is written then, before the boot's first Nano, and waits for the home's first look (nanoprompt::startNotice).
//! There is room for one banner only, and after a hang the battery is often low: another module's notice may take its
//! place before the home is up. So it is written again until Nano says that it has shown it ([`SHOWN_KEY`]). "told"
//! then keeps a session started again from repeating it. A later start says nothing: the note on the card says "off" by
//! then.

use super::battery::{TOAST_KEY, write_notice};
use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module};

pub fn make() -> Box<dyn Module> {
    Box::new(SleepNotice::default())
}

pub const DEEP_FAILED_KEY: &str = "sys.thimsy.power.deep_failed";
/// Nano's kDeepSleepFailedKey (nano/NanoPrompt.h)
const NOTICE: &str = "deep_sleep_failed";
/// The last such notice Nano showed
pub const SHOWN_KEY: &str = "sys.gammaos.prompt.toast_start";
/// The longest Nano shows a banner
const SHOWN: Ms = 10_000;
/// The notice in its place has been up that long.
pub const AGAIN: Ms = SHOWN + 2000;

const TIMER_LOOK: i32 = 1;

#[derive(Default)]
struct SleepNotice {
    /// Our banner's generation, while it waits to be shown
    banner: Option<Vec<u8>>,
}

impl SleepNotice {
    fn tell(&mut self, ctx: &Context) {
        self.banner = None;
        if write_notice(ctx, NOTICE, "", SHOWN) {
            self.banner = ctx.store().get(TOAST_KEY.as_bytes());
        }
        ctx.set_timer_in(TIMER_LOOK, AGAIN);
    }

    fn seen(&mut self, ctx: &Context) -> bool {
        if self.banner.is_none() || ctx.store().get(SHOWN_KEY.as_bytes()) != self.banner {
            return false;
        }
        self.banner = None;
        ctx.cancel_timer(TIMER_LOOK);
        ctx.set(DEEP_FAILED_KEY, "told");
        true
    }
}

impl Module for SleepNotice {
    fn name(&self) -> &'static str {
        "SleepNotice"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.watch(SHOWN_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        if ctx.is_on(DEEP_FAILED_KEY) {
            self.tell(ctx);
        }
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, _value: &[u8]) {
        self.seen(ctx);
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        if self.seen(ctx) {
            return;
        }
        if self.banner.is_some() && ctx.store().get(TOAST_KEY.as_bytes()) == self.banner {
            ctx.set_timer_in(TIMER_LOOK, AGAIN); // still there: no home has looked yet
        } else {
            self.tell(ctx);
        }
    }
}
