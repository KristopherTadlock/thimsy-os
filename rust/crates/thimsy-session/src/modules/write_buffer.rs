// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! WriteBuffer: the kernel write buffer's size while storage is written (nano-144 wbuf-1 to wbuf-6;
//! docs/linux/DECISIONS.md CU-W40-D8-6). Nano's shared controller (nano/NanoWriteBuffer.h) decides the size, so one
//! slow card does not fill the page cache and hold up every thread that touches storage. On Android Nano writes
//! /proc/sys/vm/dirty_bytes and dirty_background_bytes itself. On Linux Nano runs as user nano (OA-27) and cannot, so
//! its WriteBuffer seam (nano/platform/linux/WriteBuffer.cpp) asks here through sys.thimsy.wbuf.cap. This module, root,
//! applies the request by the same rules (nano_rules::write_buffer_cap: the range, half of it as the background part,
//! the order of the two writes) and answers in sys.thimsy.wbuf.applied: the cap, or "error:<cap>" when a write failed.
//! S00base sets the idle size at boot; this module only follows Nano's requests.

use nano_rules::write_buffer_cap::{
    CAP_APPLIED_KEY, CAP_ERROR, CAP_REQUEST_KEY, DIRTY_BACKGROUND_BYTES, DIRTY_BYTES, MAX_CAP,
    MIN_CAP, background_first, background_for, cap_ok, parse_cap,
};
use thimsy_base::show;

use crate::core::module::{Context, Declarations, Module};

pub fn make() -> Box<dyn Module> {
    Box::new(WriteBuffer::default())
}

/// A file, and the number for it.
pub type Write = (&'static str, i64);

/// What a request (a whole number of bytes) does with the cap in force now, None when that is not known: the files in
/// the order to write them, or why it is refused.
pub fn plan_for(request: &[u8], was: Option<i64>) -> Result<[Write; 2], String> {
    let cap = parse_cap(request).ok_or("not a size")?;
    if !cap_ok(cap) {
        return Err(format!("outside {MIN_CAP}..{MAX_CAP}"));
    }
    let limit = (DIRTY_BYTES, cap);
    let background = (DIRTY_BACKGROUND_BYTES, background_for(cap));
    Ok(if background_first(cap, was) {
        [background, limit]
    } else {
        [limit, background]
    })
}

#[derive(Default)]
struct WriteBuffer {
    last_error: String,
}

impl WriteBuffer {
    fn apply(&mut self, ctx: &Context, value: &[u8]) {
        if value.is_empty() {
            return; // nothing asked yet
        }
        let answer = |text: &[u8]| {
            ctx.set(CAP_APPLIED_KEY, text);
        };
        let now = ctx.sysfs().read_line(DIRTY_BYTES);
        let writes = match plan_for(value, now.and_then(|line| parse_cap(&line))) {
            Ok(writes) => writes,
            Err(why) => {
                ctx.log(format!("write buffer: refused \"{}\" ({why})", show(value)));
                return;
            }
        };
        let write = |(path, bytes): Write| ctx.sysfs().write(path, bytes.to_string());
        match writes.into_iter().try_for_each(write) {
            Ok(()) => {
                self.last_error.clear();
                answer(value);
            }
            Err(why) => {
                answer(&[CAP_ERROR.as_bytes(), value].concat());
                // Once per kind of failure: Nano asks again at each look while it fails.
                if why != self.last_error {
                    let size = show(value);
                    ctx.log(format!("write buffer: cannot set {size} bytes: {why}"));
                }
                self.last_error = why;
                // Nano's retry writes the same size again: a key watch alone would never tell of it.
                ctx.hear_next_write(CAP_REQUEST_KEY);
            }
        }
    }
}

impl Module for WriteBuffer {
    fn name(&self) -> &'static str {
        "WriteBuffer"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.watch(CAP_REQUEST_KEY);
    }

    /// A request standing when the session (re)starts: applied again (the run directory outlives a respawn; the files
    /// may have been set since).
    fn start(&mut self, ctx: &Context) -> bool {
        self.apply(ctx, &ctx.value(CAP_REQUEST_KEY));
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, value: &[u8]) {
        self.apply(ctx, value);
    }
}
