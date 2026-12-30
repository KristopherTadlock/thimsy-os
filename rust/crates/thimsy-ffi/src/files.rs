// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy/atomic_file.h, thimsy/uevent.h and the inotify watcher of thimsy/watch.h.

use std::ffi::{c_char, c_void};
use std::sync::Arc;

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::watch::{Event, Inotify, Watcher};
use thimsy_base::{sys, uevent};

use crate::{Give, Text, give};

/// 0, or the error's errno.
fn errno(result: std::io::Result<()>) -> i32 {
    result.err().map_or(0, |e| sys::code(&e))
}

/// 0, or the errno with why in `error`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_file_write(
    path: Text,
    data: Text,
    mode: u32,
    durable: bool,
    keep_owner: bool,
    error: Give,
    context: *mut c_void,
) -> i32 {
    let options = WriteOptions {
        mode,
        durable,
        keep_owner,
    };
    // SAFETY: the crate's rules.
    let (path, data) = unsafe { (path.bytes(), data.bytes()) };
    match atomic_file::write(path, data, &options) {
        Ok(()) => 0,
        Err(e) => {
            // SAFETY: the crate's rules.
            unsafe { give(error, context, &e.text) };
            e.errno
        }
    }
}

/// The whole file, `regular` as readRegularFile, whose `max` holds for that alone: 0, or the errno.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_file_read(
    path: Text,
    regular: bool,
    max: u64,
    out: Give,
    context: *mut c_void,
) -> i32 {
    // SAFETY: the crate's rules.
    let path = unsafe { path.bytes() };
    let read = if regular {
        atomic_file::read_regular(path, max)
    } else {
        atomic_file::read(path)
    };
    errno(read.map(|data| {
        // SAFETY: the crate's rules.
        unsafe { give(out, context, &data) }
    }))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_file_temp_prefix(path: Text, out: Give, context: *mut c_void) {
    // SAFETY: the crate's rules.
    unsafe { give(out, context, &atomic_file::temp_prefix(path.bytes())) };
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_file_remove_stale_temps(path: Text) {
    // SAFETY: the crate's rules.
    atomic_file::remove_stale_temps(unsafe { path.bytes() });
}

/// 0, or the errno.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_make_dirs(dir: Text, mode: u32) -> i32 {
    // SAFETY: the crate's rules.
    errno(atomic_file::make_dirs(unsafe { dir.bytes() }, mode))
}

/// `hook` gets the temp path, with its NUL. Null: none.
#[unsafe(no_mangle)]
pub extern "C" fn thimsy_file_set_test_hook(
    hook: Option<unsafe extern "C" fn(temp: *const c_char)>,
) {
    atomic_file::set_test_hook(hook.map(|hook| -> atomic_file::WriteHook {
        Arc::new(move |temp| {
            if let Ok(temp) = sys::c_string(temp) {
                // SAFETY: the crate's rules; the string outlives the call.
                unsafe { hook(temp.as_ptr()) };
            }
        })
    }));
}

// ---- uevents -----------------------------------------------------------------------------------

/// What a message's header and numbers say. `major` and `minor` are -1 for none.
#[repr(C)]
pub struct Uevent {
    action: Text,
    devpath: Text,
    major: i32,
    minor: i32,
    seqnum: u64,
}

/// Gives the message to `take` and each KEY=VALUE to `pair`, or, when it is none, why to `error`; all with the same
/// context.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_uevent_parse(
    message: Text,
    take: unsafe extern "C" fn(context: *mut c_void, event: *const Uevent),
    pair: unsafe extern "C" fn(context: *mut c_void, key: Text, value: Text),
    error: Give,
    context: *mut c_void,
) -> bool {
    // SAFETY: the crate's rules.
    match uevent::parse(unsafe { message.bytes() }) {
        Ok(event) => {
            let about = Uevent {
                action: Text::new(&event.action),
                devpath: Text::new(&event.devpath),
                major: event.major.unwrap_or(-1),
                minor: event.minor.unwrap_or(-1),
                seqnum: event.seqnum,
            };
            // SAFETY: the crate's rules.
            unsafe { take(context, &about) };
            for (key, value) in &event.env {
                // SAFETY: the crate's rules.
                unsafe { pair(context, Text::new(key), Text::new(value)) };
            }
            true
        }
        Err(why) => {
            // SAFETY: the crate's rules.
            unsafe { give(error, context, &why) };
            false
        }
    }
}

// ---- the watcher -------------------------------------------------------------------------------

/// Takes one event of a watcher.
pub type TakeEvent = unsafe extern "C" fn(context: *mut c_void, dir: Text, name: Text, what: u32);

/// Null when inotify is unavailable.
#[unsafe(no_mangle)]
pub extern "C" fn thimsy_inotify_new() -> *mut Inotify {
    Inotify::new().map_or(std::ptr::null_mut(), |w| Box::into_raw(Box::new(w)))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_inotify_free(watcher: *mut Inotify) {
    // SAFETY: the crate's rules: thimsy_inotify_new's Box.
    drop(unsafe { Box::from_raw(watcher) });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_inotify_add_dir(watcher: *const Inotify, dir: Text) -> bool {
    // SAFETY: the crate's rules.
    unsafe { (*watcher).add_dir(dir.bytes()) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_inotify_wait(
    watcher: *const Inotify,
    timeout_ms: i32,
    take: TakeEvent,
    context: *mut c_void,
) -> bool {
    let mut events: Vec<Event> = Vec::new();
    // SAFETY: the crate's rules.
    let fine = unsafe { (*watcher).wait(&mut events, timeout_ms) };
    for e in &events {
        // SAFETY: the crate's rules.
        unsafe { take(context, Text::new(&e.dir), Text::new(&e.name), e.what) };
    }
    fine
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_inotify_wake(watcher: *const Inotify) {
    // SAFETY: the crate's rules.
    unsafe { (*watcher).wake() };
}
