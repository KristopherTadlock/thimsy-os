// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy/config.h. Its functions may be called from any thread, as the store's.

use std::ffi::c_void;
use std::sync::Arc;
use std::time::Duration;

use thimsy_base::config::{self, ConfigStore, Map, Roots, SetError};
use thimsy_base::watch::{Event, Watcher};

use crate::{Give, Text, give, slice};

/// ConfigStore::SetResult's values.
fn result(set: Result<(), SetError>) -> i32 {
    match set {
        Ok(()) => 0,
        Err(SetError::InvalidKey) => 1,
        Err(SetError::ValueTooLong) => 2,
        Err(SetError::InvalidValue) => 3,
        Err(SetError::ReadOnly) => 4,
        Err(SetError::IoError) => 5,
    }
}

/// Null with why in `error`; else the run dir as the store uses it in `run_dir_used`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_open(
    persist_file: Text,
    run_dir: Text,
    run_dir_used: Give,
    used_context: *mut c_void,
    error: Give,
    error_context: *mut c_void,
) -> *mut ConfigStore {
    // SAFETY: the crate's rules.
    let roots = unsafe {
        Roots {
            persist_file: persist_file.bytes().to_vec(),
            run_dir: run_dir.bytes().to_vec(),
        }
    };
    match ConfigStore::open(&roots) {
        Ok(store) => {
            // SAFETY: the crate's rules.
            unsafe { give(run_dir_used, used_context, &store.roots().run_dir) };
            Box::into_raw(Box::new(store))
        }
        Err(why) => {
            // SAFETY: the crate's rules.
            unsafe { give(error, error_context, &why) };
            std::ptr::null_mut()
        }
    }
}

/// Stops watching first.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_free(store: *mut ConfigStore) {
    // SAFETY: the crate's rules: thimsy_store_open's Box.
    drop(unsafe { Box::from_raw(store) });
}

/// False when the key is unset.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_get(
    store: *const ConfigStore,
    key: Text,
    out: Give,
    context: *mut c_void,
) -> bool {
    // SAFETY: the crate's rules.
    match unsafe { (*store).get(key.bytes()) } {
        Some(value) => {
            // SAFETY: the crate's rules.
            unsafe { give(out, context, &value) };
            true
        }
        None => false,
    }
}

/// A SetResult.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_set(
    store: *const ConfigStore,
    key: Text,
    value: Text,
) -> i32 {
    // SAFETY: the crate's rules.
    result(unsafe { (*store).set(key.bytes(), value.bytes()) })
}

/// `keys` and `values` have `count` each. A SetResult, and each key stored in `added`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_set_defaults(
    store: *const ConfigStore,
    keys: *const Text,
    values: *const Text,
    count: usize,
    added: Give,
    context: *mut c_void,
) -> i32 {
    // SAFETY: the crate's rules.
    let (keys, values) = unsafe { (slice(keys, count), slice(values, count)) };
    let defaults: Map = keys
        .iter()
        .zip(values)
        // SAFETY: the crate's rules.
        .map(|(key, value)| unsafe { (key.bytes().to_vec(), value.bytes().to_vec()) })
        .collect();
    // SAFETY: the crate's rules.
    let set = unsafe { (*store).set_defaults(&defaults) };
    result(set.map(|stored| {
        for key in stored {
            // SAFETY: the crate's rules.
            unsafe { give(added, context, &key) };
        }
    }))
}

/// Takes a key and its value.
pub type TakePair = unsafe extern "C" fn(context: *mut c_void, key: Text, value: Text);

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_list(
    store: *const ConfigStore,
    prefix: Text,
    take: TakePair,
    context: *mut c_void,
) {
    // SAFETY: the crate's rules.
    for (key, value) in unsafe { (*store).list(prefix.bytes()) } {
        // SAFETY: the crate's rules.
        unsafe { take(context, Text::new(&key), Text::new(&value)) };
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_serial(store: *const ConfigStore, key: Text) -> u32 {
    // SAFETY: the crate's rules.
    unsafe { (*store).serial(key.bytes()) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_wait_change(
    store: *const ConfigStore,
    key: Text,
    old: u32,
    timeout_ms: i32,
) -> bool {
    let timeout = u64::try_from(timeout_ms).ok().map(Duration::from_millis);
    // SAFETY: the crate's rules.
    unsafe { (*store).wait_change(key.bytes(), old, timeout) }
}

/// A C++ object that any thread may use, and what deletes it.
struct Owned {
    context: *mut c_void,
    free: unsafe extern "C" fn(context: *mut c_void),
}

// SAFETY: the crate's rules for what is given with a `free`: an observer and a watcher are called from any thread,
// as thimsy/config.h and thimsy/watch.h have it.
unsafe impl Send for Owned {}
// SAFETY: as above.
unsafe impl Sync for Owned {}

impl Drop for Owned {
    fn drop(&mut self) {
        // SAFETY: the two came together, and this is the one owner.
        unsafe { (self.free)(self.context) };
    }
}

/// `free` is called with the context when the observer is gone for good.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_add_observer(
    store: *const ConfigStore,
    key_or_prefix: Text,
    observer: TakePair,
    context: *mut c_void,
    free: unsafe extern "C" fn(context: *mut c_void),
) -> i32 {
    let owned = Owned { context, free };
    let observer = Arc::new(move |key: &[u8], value: &[u8]| {
        let owned = &owned;
        // SAFETY: the crate's rules; `owned` keeps the context.
        unsafe { observer(owned.context, Text::new(key), Text::new(value)) };
    });
    // SAFETY: the crate's rules.
    unsafe { (*store).add_observer(key_or_prefix.bytes(), observer) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_remove_observer(store: *const ConfigStore, id: i32) {
    // SAFETY: the crate's rules.
    unsafe { (*store).remove_observer(id) };
}

/// A thimsy::Watcher of C++'s: the tests'.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct WatcherCalls {
    add_dir: unsafe extern "C" fn(context: *mut c_void, dir: Text) -> bool,
    /// Gives each event to `take` with `events`.
    wait: unsafe extern "C" fn(
        context: *mut c_void,
        timeout_ms: i32,
        take: crate::files::TakeEvent,
        events: *mut c_void,
    ) -> bool,
    wake: unsafe extern "C" fn(context: *mut c_void),
    free: unsafe extern "C" fn(context: *mut c_void),
}

struct CppWatcher {
    calls: WatcherCalls,
    owned: Owned,
}

/// Puts an event into the Vec that CppWatcher::wait passes.
unsafe extern "C" fn push_event(events: *mut c_void, dir: Text, name: Text, what: u32) {
    // SAFETY: the context is that Vec, and nothing else uses it during the call.
    let events = unsafe { &mut *events.cast::<Vec<Event>>() };
    // SAFETY: the crate's rules.
    let (dir, name) = unsafe { (dir.bytes().to_vec(), name.bytes().to_vec()) };
    events.push(Event { dir, name, what });
}

impl Watcher for CppWatcher {
    fn add_dir(&self, dir: &[u8]) -> bool {
        // SAFETY: the crate's rules.
        unsafe { (self.calls.add_dir)(self.owned.context, Text::new(dir)) }
    }

    fn wait(&self, out: &mut Vec<Event>, timeout_ms: i32) -> bool {
        let events = std::ptr::from_mut(out).cast();
        // SAFETY: the crate's rules; push_event is what takes `events`.
        unsafe { (self.calls.wait)(self.owned.context, timeout_ms, push_event, events) }
    }

    fn wake(&self) {
        // SAFETY: the crate's rules.
        unsafe { (self.calls.wake)(self.owned.context) };
    }
}

/// `calls` null: inotify. Otherwise the watcher is `context`, which `calls.free` is called with when the store is done
/// with it, also when this returns false.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_start_watching(
    store: *const ConfigStore,
    calls: *const WatcherCalls,
    context: *mut c_void,
) -> bool {
    // SAFETY: the crate's rules.
    let (store, calls) = unsafe { (&*store, calls.as_ref()) };
    match calls {
        None => store.start_watching(),
        Some(&calls) => {
            let free = calls.free;
            store.start_watching_with(Arc::new(CppWatcher {
                calls,
                owned: Owned { context, free },
            }))
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_stop_watching(store: *const ConfigStore) {
    // SAFETY: the crate's rules.
    unsafe { (*store).stop_watching() };
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_watching(store: *const ConfigStore) -> bool {
    // SAFETY: the crate's rules.
    unsafe { (*store).is_watching() }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_seal(store: *const ConfigStore) -> bool {
    // SAFETY: the crate's rules.
    unsafe { (*store).seal_read_only() }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_store_sealed(store: *const ConfigStore) -> bool {
    // SAFETY: the crate's rules.
    unsafe { (*store).read_only_sealed() }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_key_valid(key: Text) -> bool {
    // SAFETY: the crate's rules.
    config::is_valid_key(unsafe { key.bytes() })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_key_secret(key: Text) -> bool {
    // SAFETY: the crate's rules.
    config::is_secret_key(unsafe { key.bytes() })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_key_run_mode(key: Text) -> u32 {
    // SAFETY: the crate's rules.
    config::run_key_mode(unsafe { key.bytes() })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_value_escape(value: Text, out: Give, context: *mut c_void) {
    // SAFETY: the crate's rules.
    unsafe { give(out, context, &config::escape_value(value.bytes())) };
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_value_unescape(text: Text, out: Give, context: *mut c_void) {
    // SAFETY: the crate's rules.
    unsafe { give(out, context, &config::unescape_value(text.bytes())) };
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_value_redact(
    key: Text,
    value: Text,
    out: Give,
    context: *mut c_void,
) {
    // SAFETY: the crate's rules.
    unsafe {
        give(
            out,
            context,
            config::redact_value(key.bytes(), value.bytes()),
        )
    };
}
