// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The config store: Android's system property key names and limits on plain files.
//!
//! - `persist.*`: one file ([`Roots::persist_file`], mode 0600): sorted "key=value" lines, values escaped
//!   (\n, \\); read-modify-write under flock on "persist.lock" beside it, then an atomic, durable replace. A
//!   set that changes nothing leaves the file alone.
//! - `ro.*`: `<run_dir>/ro/<key>`, written once at boot (thimsy-prop boot), then sealed: any later set is
//!   refused, as on Android.
//! - others: `<run_dir>/<key>`, one file per key (tmpfs), replaced atomically, no lock; mode 0660, 0640 for a
//!   secret key ([`run_key_mode`]). The run dir is root:nano 2770 on a device (S00base; OA-27,
//!   nonroot_nano_plan.md 4.2), so a key's file takes group nano and Nano, as user nano, reads and writes the
//!   store as root does; ro/ stays root 0755.
//!
//! As on Android, an empty value is the same as an unset key: setting "" removes it, and [`ConfigStore::get`]
//! returns the default for it. Values are limited to 91 bytes (PROP_VALUE_MAX - 1) except ro.*. The image's
//! defaults for persist.* keys are seeded into the same file ([`ConfigStore::set_defaults`]), so a default is
//! stored exactly as a value the user chose is.

use std::collections::BTreeMap;
use std::fs::{File, OpenOptions};
use std::io;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{MetadataExt, OpenOptionsExt};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, RwLock, RwLockReadGuard, RwLockWriteGuard};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use crate::atomic_file::{self, WriteOptions};
use crate::watch::{self, Inotify, Watcher};
use crate::{path as as_path, sys};

/// The longest value Android stores for a key that is not ro.* (PROP_VALUE_MAX - 1).
pub const MAX_VALUE_LENGTH: usize = 91;

/// The largest persist file the store reads (thousands of keys at MAX_VALUE_LENGTH). The file is nano's and
/// root reads it; a bigger one is not read, like a link or a FIFO at its name: a store opened then gives the
/// defaults, one that was open before keeps the values it read last, and a write returns IoError, until the
/// file is smaller.
pub const MAX_PERSIST_FILE_BYTES: u64 = 1 << 20;

/// The largest file a runtime or read-only key's value is read from. A bigger one, which a program that may
/// write the folder can leave there, reads as no value instead of filling the memory of whoever reads it.
pub const MAX_KEY_FILE_BYTES: u64 = 64 << 10;

const PERSIST: &[u8] = b"persist.";
const RO: &[u8] = b"ro.";

fn is_ro(key: &[u8]) -> bool {
    key.starts_with(RO)
}

fn is_persist(key: &[u8]) -> bool {
    key.starts_with(PERSIST)
}

/// A key's value by its name, both as bytes.
pub type Map = BTreeMap<Vec<u8>, Vec<u8>>;

/// Android's legal property names: [A-Za-z0-9_.:@-], not starting or ending with '.', no "..". Thimsy also
/// limits the length to 255 bytes, since a name is a file name in the run dir.
pub fn is_valid_key(key: &[u8]) -> bool {
    let legal = |c: &u8| c.is_ascii_alphanumeric() || b"_.-@:".contains(c);
    (1..=255).contains(&key.len())
        && key.iter().all(legal)
        && !key.starts_with(b".")
        && !key.ends_with(b".")
        && !key.windows(2).any(|pair| pair == b"..")
}

/// Keys whose values must not be printed: their lower-cased name contains one of these. "tgdbkey" is the
/// user's TheGamesDB key; a provider's playlist address ("iptv.url", "radio.url") holds the account's name and
/// password. Errs on the side of redacting. test_prefs.py holds this list to prefs.json's secret rows.
const SECRET_WORDS: [&str; 11] = [
    "pw",
    "pass",
    "token",
    "secret",
    "ssdev",
    "psk",
    "apikey",
    "tgdbkey",
    "credential",
    "iptv.url",
    "radio.url",
];

pub fn is_secret_key(key: &[u8]) -> bool {
    let lower = key.to_ascii_lowercase();
    SECRET_WORDS
        .iter()
        .any(|word| lower.windows(word.len()).any(|w| w == word.as_bytes()))
}

/// The mode of a runtime key's file (not persist.*, not ro.*): 0660, or 0640 for a secret key, which the group
/// (nano) may read but only its owner write.
pub fn run_key_mode(key: &[u8]) -> u32 {
    if is_secret_key(key) { 0o640 } else { 0o660 }
}

/// "<redacted>" for a secret key with a non-empty value, else the value itself.
pub fn redact_value<'a>(key: &[u8], value: &'a [u8]) -> &'a [u8] {
    if !value.is_empty() && is_secret_key(key) {
        b"<redacted>"
    } else {
        value
    }
}

/// The persist file's line escaping (\n and \\; \r too, for safety).
pub fn escape_value(value: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(value.len());
    for &c in value {
        match c {
            b'\\' => out.extend_from_slice(b"\\\\"),
            b'\n' => out.extend_from_slice(b"\\n"),
            b'\r' => out.extend_from_slice(b"\\r"),
            _ => out.push(c),
        }
    }
    out
}

/// What [`escape_value`] was given.
pub fn unescape_value(text: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    let mut rest = text.iter();
    while let Some(&c) = rest.next() {
        out.push(match c {
            b'\\' => match rest.next() {
                Some(b'n') => b'\n',
                Some(b'r') => b'\r',
                Some(&other) => other,
                None => b'\\',
            },
            _ => c,
        });
    }
    out
}

fn parse_persist(text: &[u8]) -> Map {
    let mut map = Map::new();
    for line in text.split(|&c| c == b'\n') {
        if line.starts_with(b"#") {
            continue;
        }
        let Some(eq) = line.iter().position(|&c| c == b'=') else {
            continue;
        };
        let key = &line[..eq];
        if is_valid_key(key) && is_persist(key) {
            let value = unescape_value(&line[eq + 1..]);
            if !value.is_empty() {
                map.insert(key.to_vec(), value);
            }
        }
    }
    map
}

fn format_persist(map: &Map) -> Vec<u8> {
    let mut out =
        b"# Thimsy persistent settings (persist.*), written by libthimsy. Use thimsy-prop to change them.\n"
            .to_vec();
    for (key, value) in map {
        out.extend_from_slice(key);
        out.push(b'=');
        out.extend_from_slice(&escape_value(value));
        out.push(b'\n');
    }
    out
}

/// One key's file; empty when it does not exist. The run dir is group nano's and root's programs read keys
/// there: a link or a FIFO under a key's name is not a value (read_regular).
fn read_value_file(path: &[u8]) -> Vec<u8> {
    atomic_file::read_regular(path, MAX_KEY_FILE_BYTES).unwrap_or_default()
}

/// What tells a file from the one that was read before; None when there is none.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Stamp {
    device: u64,
    inode: u64,
    size: u64,
    modified: (i64, i64),
}

fn stamp_of(path: &[u8]) -> Option<Stamp> {
    let about = std::fs::metadata(as_path(path)).ok()?;
    Some(Stamp {
        device: about.dev(),
        inode: about.ino(),
        size: about.size(),
        modified: (about.mtime(), about.mtime_nsec()),
    })
}

/// A key and the value it has now, empty when it was removed.
type Change = (Vec<u8>, Vec<u8>);

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Roots {
    /// Such as /storage/.config/thimsy/persist.props
    pub persist_file: Vec<u8>,
    /// Such as /run/thimsy/props
    pub run_dir: Vec<u8>,
}

impl Roots {
    /// The roots on a device; THIMSY_PERSIST_FILE and THIMSY_RUN_DIR override them (tests, tools).
    pub fn from_env() -> Self {
        let or = |name: &str, default: &str| match std::env::var_os(name) {
            Some(value) if !value.is_empty() => value.as_bytes().to_vec(),
            _ => default.into(),
        };
        Self {
            persist_file: or(
                "THIMSY_PERSIST_FILE",
                "/storage/.config/thimsy/persist.props",
            ),
            run_dir: or("THIMSY_RUN_DIR", "/run/thimsy/props"),
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SetError {
    InvalidKey,
    /// Over MAX_VALUE_LENGTH, for a key that is not ro.*
    ValueTooLong,
    /// Contains a NUL byte
    InvalidValue,
    /// ro.* after sealing, or an ro.* key that already has a value
    ReadOnly,
    IoError,
}

impl std::fmt::Display for SetError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Self::InvalidKey => "invalid key",
            Self::ValueTooLong => "value longer than 91 bytes",
            Self::InvalidValue => "value contains a NUL byte",
            Self::ReadOnly => "read-only key",
            Self::IoError => "I/O error",
        })
    }
}

/// Called with a key and its value, which is empty when the key was removed.
pub type Observer = Arc<dyn Fn(&[u8], &[u8]) + Send + Sync>;

#[derive(Clone)]
struct Observing {
    id: i32,
    pattern: Vec<u8>,
    prefix: bool,
    observer: Observer,
}

impl Observing {
    fn wants(&self, key: &[u8]) -> bool {
        if self.prefix || self.pattern.is_empty() {
            key.starts_with(&self.pattern)
        } else {
            key == self.pattern
        }
    }
}

/// One set under way, from before it writes until its own look at the key. The watcher often sees the new file
/// first (a persist.* set still has a folder fsync to wait for): the cache takes the value then, but the change
/// is left to the set, which tells the observers of it once, on its own thread. Told by the watcher as well,
/// one set would act twice, or an older value of the key could reach an observer after a newer one.
struct OwnSet {
    id: u64,
    key: Vec<u8>,
    value: Vec<u8>,
    /// The cache took the value.
    seen: bool,
}

/// What the store knows of its files.
#[derive(Default)]
struct Known {
    /// Every key with a non-empty value
    cache: Map,
    serials: BTreeMap<Vec<u8>, u32>,
    persist_stamp: Option<Stamp>,
    own_sets: Vec<OwnSet>,
    next_own_set: u64,
}

impl Known {
    /// Records a value seen for key (empty: removed).
    fn apply(&mut self, key: &[u8], value: Vec<u8>, changes: &mut Vec<Change>) {
        let had = self.cache.get(key).map_or(&[][..], Vec::as_slice);
        if had == value {
            return;
        }
        if value.is_empty() {
            self.cache.remove(key);
        } else {
            self.cache.insert(key.to_vec(), value.clone());
        }
        let serial = self.serials.entry(key.to_vec()).or_default();
        *serial = serial.wrapping_add(1);
        for own in &mut self.own_sets {
            if own.key == key && own.value == value {
                own.seen = true;
                return;
            }
        }
        changes.push((key.to_vec(), value));
    }

    /// Makes the keys that `among` accepts those of `now`, and no others.
    fn replace(&mut self, among: impl Fn(&[u8]) -> bool, now: Map, changes: &mut Vec<Change>) {
        let gone: Vec<_> = self
            .cache
            .keys()
            .filter(|&k| among(k) && !now.contains_key(k))
            .cloned()
            .collect();
        for key in gone {
            self.apply(&key, Vec::new(), changes);
        }
        for (key, value) in now {
            self.apply(&key, value, changes);
        }
    }
}

struct Inner {
    roots: Roots,
    persist_dir: Vec<u8>,
    persist_base: Vec<u8>,
    lock_path: Vec<u8>,
    ro_dir: Vec<u8>,
    seal_path: Vec<u8>,

    known: RwLock<Known>,
    wait_lock: Mutex<()>,
    waiting: Condvar,
    persist_write: Mutex<()>,
    observers: Mutex<Vec<Observing>>,
    next_observer: Mutex<i32>,
    is_watching: AtomicBool,
    stop: AtomicBool,
}

struct Watching {
    watcher: Arc<dyn Watcher>,
    thread: JoinHandle<()>,
}

/// The store. Every method may be called from any thread.
pub struct ConfigStore {
    inner: Arc<Inner>,
    watching: Mutex<Option<Watching>>,
}

/// The watcher's thread runs the observers of C++ programs too, which had a C++ thread's stack before.
const WATCH_STACK: usize = 8 << 20;

impl ConfigStore {
    /// Creates the directories it needs and loads the current values.
    pub fn open(roots: &Roots) -> Result<Self, Vec<u8>> {
        if roots.persist_file.is_empty() || roots.run_dir.is_empty() {
            return Err(b"empty root".to_vec());
        }
        let mut roots = roots.clone();
        while roots.run_dir.len() > 1 && roots.run_dir.ends_with(b"/") {
            roots.run_dir.pop();
        }
        let (persist_dir, persist_base) = atomic_file::split(&roots.persist_file);
        if persist_base.is_empty() {
            return Err([b"no file name in ", &roots.persist_file[..]].concat());
        }
        let ro_dir = [&roots.run_dir, &b"/ro"[..]].concat();
        for (dir, mode) in [(persist_dir, 0o700), (&ro_dir, 0o755)] {
            atomic_file::make_dirs(dir, mode).map_err(|e| {
                let why = sys::strerror(sys::code(&e));
                [b"can't create ", dir, b": ", why.as_bytes()].concat()
            })?;
        }
        let inner = Inner {
            persist_dir: persist_dir.to_vec(),
            persist_base: persist_base.to_vec(),
            lock_path: [persist_dir, b"/persist.lock"].concat(),
            seal_path: [&ro_dir, &b"/.sealed"[..]].concat(),
            ro_dir,
            roots,
            known: RwLock::default(),
            wait_lock: Mutex::default(),
            waiting: Condvar::new(),
            persist_write: Mutex::default(),
            observers: Mutex::default(),
            next_observer: Mutex::new(1),
            is_watching: AtomicBool::new(false),
            stop: AtomicBool::new(false),
        };
        inner.rescan(&mut inner.know(), &mut Vec::new());
        Ok(Self {
            inner: Arc::new(inner),
            watching: Mutex::new(None),
        })
    }

    pub fn roots(&self) -> &Roots {
        &self.inner.roots
    }

    /// The value; None when the key is unset. While watching, this reads the cache the watcher keeps current;
    /// otherwise it reads the key's file (persist: when the file changed), so a short-lived process always sees
    /// other processes' writes.
    pub fn get(&self, key: &[u8]) -> Option<Vec<u8>> {
        if !is_valid_key(key) {
            return None;
        }
        if self.is_watching() {
            return self.inner.see().cache.get(key).cloned();
        }
        let mut known = self.inner.know();
        // A read-through: serials bump, observers are not called.
        self.inner.refresh_key(&mut known, key, &mut Vec::new());
        known.cache.get(key).cloned()
    }

    pub fn get_or(&self, key: &str, default: &str) -> Vec<u8> {
        self.get(key.as_bytes()).unwrap_or_else(|| default.into())
    }

    /// Stores a value (Android's rules, see SetError). Observers run after the value is stored, before this
    /// returns.
    pub fn set(&self, key: &[u8], value: &[u8]) -> Result<(), SetError> {
        if !is_valid_key(key) {
            return Err(SetError::InvalidKey);
        }
        if value.contains(&0) {
            return Err(SetError::InvalidValue);
        }
        if !is_ro(key) && value.len() > MAX_VALUE_LENGTH {
            return Err(SetError::ValueTooLong);
        }
        let inner = &*self.inner;
        let mut changes = Vec::new();
        let own = inner.begin_own_set(key, value);
        if is_persist(key) {
            inner.write_persist(key, value, &mut changes)?;
        } else {
            if !inner.write_key(key, value)? {
                return Ok(());
            }
            // What the file holds now, not the value written: another thread or process may have written the key
            // since, and its value must not be put back by this one's (the watcher may have seen both writes
            // already, so nothing would correct the cache).
            inner.refresh_key(&mut inner.know(), key, &mut changes);
        }
        if own.finish() {
            // In front of what was found after it.
            changes.insert(0, (key.to_vec(), value.to_vec()));
        }
        inner.publish(&changes);
        Ok(())
    }

    /// Seeds persist.* defaults (thimsy-prop boot --defaults, OA-35): each key of `defaults` that has no value
    /// yet is stored, as set() would store it, all in one read-modify-write under the persist lock. A key that
    /// already has a value keeps it (a default never replaces a stored choice), and an empty default is
    /// skipped. Every key must be a valid persist.* key (else InvalidKey) and every value within set()'s limits,
    /// else nothing is stored and the first offending key's error is returned. Nothing is written when every key
    /// already has a value. Returns the keys stored, sorted. Observers see each stored key.
    pub fn set_defaults(&self, defaults: &Map) -> Result<Vec<Vec<u8>>, SetError> {
        for (key, value) in defaults {
            if !is_valid_key(key) || !is_persist(key) {
                return Err(SetError::InvalidKey);
            }
            if value.contains(&0) {
                return Err(SetError::InvalidValue);
            }
            if value.len() > MAX_VALUE_LENGTH {
                return Err(SetError::ValueTooLong);
            }
        }
        let mut stored = Vec::new();
        let mut changes = Vec::new();
        self.inner.update_persist(
            |map| {
                for (key, value) in defaults {
                    if !value.is_empty() && !map.contains_key(key) {
                        map.insert(key.clone(), value.clone());
                        stored.push(key.clone());
                    }
                }
                !stored.is_empty()
            },
            &mut changes,
        )?;
        self.inner.publish(&changes);
        Ok(stored)
    }

    /// Every key with a value, sorted, optionally only those starting with `prefix`.
    pub fn list(&self, prefix: &[u8]) -> Map {
        if !self.is_watching() {
            self.inner.rescan(&mut self.inner.know(), &mut Vec::new());
        }
        let known = self.inner.see();
        let from = known.cache.range(prefix.to_vec()..);
        from.take_while(|(key, _)| key.starts_with(prefix))
            .map(|(key, value)| (key.clone(), value.clone()))
            .collect()
    }

    /// A per-process counter for the key that bumps on every change this process sees (its own sets and, while
    /// watching, other processes' writes). 0 for a key never seen set.
    pub fn serial(&self, key: &[u8]) -> u32 {
        if !self.is_watching() && is_valid_key(key) {
            self.inner
                .refresh_key(&mut self.inner.know(), key, &mut Vec::new());
        }
        self.inner.see().serials.get(key).copied().unwrap_or(0)
    }

    /// Waits until serial(key) != `old`. None waits forever. True on a change, false on timeout. Without the
    /// watcher it polls the key's file every 20 ms.
    pub fn wait_change(&self, key: &[u8], old: u32, timeout: Option<Duration>) -> bool {
        let deadline = timeout.map(|t| Instant::now() + t);
        let mut guard = lock(&self.inner.wait_lock);
        loop {
            if self.serial(key) != old {
                return true;
            }
            // Without the watcher, other processes' writes are only seen by polling the file.
            let mut step = Duration::from_millis(if self.is_watching() { 1000 } else { 20 });
            if let Some(deadline) = deadline {
                let left = deadline.saturating_duration_since(Instant::now());
                if left.is_zero() {
                    return false;
                }
                step = step.min(left + Duration::from_millis(1));
            }
            guard = self.inner.waiting.wait_timeout(guard, step).unwrap().0;
        }
    }

    /// Observers see each change after it is stored; they can't veto it. They see this process's own sets
    /// always, each once and on the thread that set the key, and other processes' writes while watching (on the
    /// watcher thread); a read-through get() that finds a change bumps the serial but calls no observer.
    /// `key_or_prefix` is a key, a prefix ending in '.' or '*' (the '*' is dropped), or empty for every key. An
    /// observer must not call stop_watching(). Returns an id for remove_observer.
    pub fn add_observer(&self, key_or_prefix: &[u8], observer: Observer) -> i32 {
        let (pattern, prefix) = match key_or_prefix {
            [start @ .., b'*'] => (start, true),
            all => (all, all.ends_with(b".")),
        };
        let id = {
            let mut next = lock(&self.inner.next_observer);
            let id = *next;
            *next += 1;
            id
        };
        lock(&self.inner.observers).push(Observing {
            id,
            pattern: pattern.to_vec(),
            prefix,
            observer,
        });
        id
    }

    pub fn remove_observer(&self, id: i32) {
        // Dropped after the lock is released: what an observer holds may have a say of its own.
        let _gone: Vec<_> = lock(&self.inner.observers)
            .extract_if(.., |o| o.id == id)
            .collect();
    }

    /// One thread watches the run dir, its ro/ dir and the persist file's dir, keeping the cache and serials
    /// current and calling observers for other processes' writes. False if the watcher can't be created or a dir
    /// can't be added.
    pub fn start_watching(&self) -> bool {
        self.is_watching() || Inotify::new().is_ok_and(|w| self.start_watching_with(Arc::new(w)))
    }

    /// The same with another watcher (the tests').
    pub fn start_watching_with(&self, watcher: Arc<dyn Watcher>) -> bool {
        let mut watching = lock(&self.watching);
        if watching.is_some() {
            return true;
        }
        let inner = &self.inner;
        if ![&inner.roots.run_dir, &inner.ro_dir, &inner.persist_dir]
            .iter()
            .all(|dir| watcher.add_dir(dir))
        {
            return false;
        }
        let mut changes = Vec::new();
        // Whatever changed before the watches existed.
        inner.rescan(&mut inner.know(), &mut changes);
        inner.stop.store(false, Ordering::SeqCst);
        inner.is_watching.store(true, Ordering::SeqCst);
        let (at, with) = (Arc::clone(inner), Arc::clone(&watcher));
        let started = std::thread::Builder::new()
            .stack_size(WATCH_STACK)
            .spawn(move || at.watch(&*with));
        let Ok(thread) = started else {
            inner.is_watching.store(false, Ordering::SeqCst);
            return false;
        };
        *watching = Some(Watching { watcher, thread });
        inner.publish(&changes);
        true
    }

    pub fn stop_watching(&self) {
        let mut watching = lock(&self.watching);
        if let Some(w) = watching.take() {
            self.inner.stop.store(true, Ordering::SeqCst);
            w.watcher.wake();
            let _ = w.thread.join();
            self.inner.is_watching.store(false, Ordering::SeqCst);
        }
    }

    pub fn is_watching(&self) -> bool {
        self.inner.is_watching.load(Ordering::SeqCst)
    }

    /// Seals the read-only keys (thimsy-prop boot, after writing them). Persists in the run dir
    /// (`<run_dir>/ro/.sealed`), so it holds for every process until the next boot.
    pub fn seal_read_only(&self) -> bool {
        let options = WriteOptions {
            mode: 0o444,
            durable: false,
            keep_owner: false,
        };
        atomic_file::write(&self.inner.seal_path, b"sealed\n", &options).is_ok()
    }

    pub fn read_only_sealed(&self) -> bool {
        self.inner.sealed()
    }
}

impl Drop for ConfigStore {
    fn drop(&mut self) {
        self.stop_watching();
    }
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap()
}

/// Takes its [`OwnSet`] back however the set ends.
struct OwnSetGuard<'a> {
    inner: &'a Inner,
    id: u64,
}

impl OwnSetGuard<'_> {
    fn take(&self) -> bool {
        let mut known = self.inner.know();
        let at = known.own_sets.iter().position(|own| own.id == self.id);
        at.is_some_and(|at| known.own_sets.remove(at).seen)
    }

    /// The set is over: whether the cache took its value while it ran.
    fn finish(self) -> bool {
        self.take()
    }
}

impl Drop for OwnSetGuard<'_> {
    fn drop(&mut self) {
        self.take();
    }
}

impl Inner {
    fn see(&self) -> RwLockReadGuard<'_, Known> {
        self.known.read().unwrap()
    }

    fn know(&self) -> RwLockWriteGuard<'_, Known> {
        self.known.write().unwrap()
    }

    fn begin_own_set(&self, key: &[u8], value: &[u8]) -> OwnSetGuard<'_> {
        let mut known = self.know();
        let id = known.next_own_set;
        known.next_own_set += 1;
        known.own_sets.push(OwnSet {
            id,
            key: key.to_vec(),
            value: value.to_vec(),
            seen: false,
        });
        OwnSetGuard { inner: self, id }
    }

    fn key_path(&self, key: &[u8]) -> Vec<u8> {
        let dir = if is_ro(key) {
            &self.ro_dir
        } else {
            &self.roots.run_dir
        };
        [dir, &b"/"[..], key].concat()
    }

    /// Re-reads the persist file if it changed since the last read.
    fn refresh_persist(&self, known: &mut Known, changes: &mut Vec<Change>) {
        let now = stamp_of(&self.roots.persist_file);
        if now == known.persist_stamp {
            return;
        }
        let mut text = Vec::new();
        if now.is_some() {
            // The persist file is nano's, in a folder nano may write, and root reads it too: only a regular file
            // under that name is read, so a link or a FIFO put there holds nobody.
            match atomic_file::read_regular(&self.roots.persist_file, MAX_PERSIST_FILE_BYTES) {
                Ok(data) => text = data,
                Err(_) => return, // next time
            }
        }
        known.persist_stamp = now;
        known.replace(is_persist, parse_persist(&text), changes);
    }

    /// Re-reads one key from disk.
    fn refresh_key(&self, known: &mut Known, key: &[u8], changes: &mut Vec<Change>) {
        if is_persist(key) {
            self.refresh_persist(known, changes);
        } else {
            known.apply(key, read_value_file(&self.key_path(key)), changes);
        }
    }

    /// Re-reads everything.
    fn rescan(&self, known: &mut Known, changes: &mut Vec<Change>) {
        self.refresh_persist(known, changes);
        let mut disk = Map::new();
        scan_dir(
            &self.roots.run_dir,
            |k| !is_ro(k) && !is_persist(k),
            &mut disk,
        );
        scan_dir(&self.ro_dir, is_ro, &mut disk);
        known.replace(|k| !is_persist(k), disk, changes);
    }

    /// Wakes wait_change and calls observers. Without `known` held.
    fn publish(&self, changes: &[Change]) {
        if changes.is_empty() {
            return;
        }
        drop(lock(&self.wait_lock));
        self.waiting.notify_all();
        let observers = lock(&self.observers).clone();
        for (key, value) in changes {
            for o in observers.iter().filter(|o| o.wants(key)) {
                (o.observer)(key, value);
            }
        }
    }

    fn sealed(&self) -> bool {
        as_path(&self.seal_path).exists()
    }

    /// Writes or removes the file of a key that is not persist.*. False when there was nothing to do.
    fn write_key(&self, key: &[u8], value: &[u8]) -> Result<bool, SetError> {
        let path = self.key_path(key);
        let mut mode = run_key_mode(key);
        if is_ro(key) {
            if self.sealed() || !read_value_file(&path).is_empty() {
                return Err(SetError::ReadOnly);
            }
            if value.is_empty() {
                return Ok(false);
            }
            mode = if is_secret_key(key) { 0o600 } else { 0o644 };
        } else if value.is_empty() {
            return match std::fs::remove_file(as_path(&path)) {
                Err(e) if e.raw_os_error() != Some(sys::ENOENT) => Err(SetError::IoError),
                _ => Ok(true),
            };
        }
        let options = WriteOptions {
            mode,
            durable: false, // tmpfs on a device
            keep_owner: false,
        };
        atomic_file::write(&path, value, &options)
            .map(|()| true)
            .map_err(|_| SetError::IoError)
    }

    /// The persist lock, for flock. On a device S00base makes it at every boot, root's with group nano and 0660,
    /// in the config folder, which is root:nano 1770 (nano_owner). It is opened without O_CREAT whenever it is
    /// there. With fs.protected_regular at 2 (S00base run_dirs) the kernel refuses an O_CREAT open, root's too,
    /// of an existing regular file in a sticky group-writable folder unless the file belongs to the folder's
    /// owner or to the caller (may_create_in_sticky): a lock that is nano's, as this library made it for nano or
    /// an older S00base gave it, would fail every persist write by root. The file is only made when it is
    /// missing, new (O_EXCL), and a link under its name is never followed: nano could otherwise have root make a
    /// file where the link points.
    fn open_lock(&self) -> io::Result<File> {
        let path = as_path(&self.lock_path);
        let mut options = OpenOptions::new();
        options
            .read(true)
            .write(true)
            .custom_flags(sys::O_NOFOLLOW)
            .mode(0o600);
        for _ in 0..4 {
            match options.create_new(false).open(path) {
                Err(e) if e.raw_os_error() == Some(sys::ENOENT) => {}
                other => return other,
            }
            match options.create_new(true).open(path) {
                // Another writer made it between the two opens: open that one.
                Err(e) if e.raw_os_error() == Some(sys::EEXIST) => {}
                other => return other,
            }
        }
        Err(io::Error::from_raw_os_error(sys::EEXIST))
    }

    /// One read-modify-write of the persist file, under persist_write and the flock: `edit` changes the file's
    /// current content and returns false when there is nothing to write (then the file is left as it is, and only
    /// the cache is brought up to date with it).
    fn update_persist(
        &self,
        edit: impl FnOnce(&mut Map) -> bool,
        changes: &mut Vec<Change>,
    ) -> Result<(), SetError> {
        let _writing = lock(&self.persist_write);
        let file = &self.roots.persist_file;
        // Closing it releases the flock: at every return.
        let locked = self.open_lock().map_err(|_| SetError::IoError)?;
        while let Err(e) = locked.lock() {
            if e.raw_os_error() != Some(sys::EINTR) {
                return Err(SetError::IoError);
            }
        }
        atomic_file::remove_stale_temps(file);
        let mut map = match atomic_file::read_regular(file, MAX_PERSIST_FILE_BYTES) {
            Ok(text) => parse_persist(&text),
            Err(e) if e.raw_os_error() == Some(sys::ENOENT) => Map::new(),
            // Not written either while a link, a FIFO or a file over MAX_PERSIST_FILE_BYTES has the file's name:
            // what was stored may only be out of reach. S00base removes such a name at the next boot.
            Err(_) => return Err(SetError::IoError),
        };
        if !edit(&mut map) {
            // The file may be newer than the cache: another process stored this very value, and the watcher has
            // not told of it yet. get() must give it once this set returned.
            self.refresh_persist(&mut self.know(), changes);
            return Ok(());
        }
        let options = WriteOptions {
            mode: 0o600,
            durable: true,
            keep_owner: true, // nano's on a device (S00base nano_owner), whoever writes it
        };
        atomic_file::write(file, &format_persist(&map), &options).map_err(|_| SetError::IoError)?;
        let mut known = self.know();
        known.persist_stamp = stamp_of(file);
        known.replace(is_persist, map, changes);
        Ok(())
    }

    /// A value the file already holds is not written again. Nano clears its Quick Resume keys at every launch and
    /// exit, on the menu's thread, mostly when they are clear already; each write is the whole file anew, with
    /// two fsyncs on the card.
    fn write_persist(
        &self,
        key: &[u8],
        value: &[u8],
        changes: &mut Vec<Change>,
    ) -> Result<(), SetError> {
        self.update_persist(
            |map| {
                if value.is_empty() {
                    map.remove(key).is_some()
                } else {
                    map.insert(key.to_vec(), value.to_vec()).as_deref() != Some(value)
                }
            },
            changes,
        )
    }

    /// The watcher's thread.
    fn watch(&self, watcher: &dyn Watcher) {
        let mut events = Vec::new();
        while !self.stop.load(Ordering::SeqCst) {
            events.clear();
            if !watcher.wait(&mut events, 1000) {
                std::thread::sleep(Duration::from_millis(50));
                continue;
            }
            if self.stop.load(Ordering::SeqCst) {
                break;
            }
            if events.is_empty() {
                continue;
            }
            let mut changes = Vec::new();
            {
                let mut known = self.know();
                for event in &events {
                    self.saw(&mut known, event, &mut changes);
                }
            }
            self.publish(&changes);
        }
    }

    fn saw(&self, known: &mut Known, event: &watch::Event, changes: &mut Vec<Change>) {
        let name = &event.name;
        if event.what & watch::OVERFLOW != 0 {
            self.rescan(known, changes);
        } else if event.dir == self.persist_dir && *name == self.persist_base {
            self.refresh_persist(known, changes);
        } else if event.dir == self.roots.run_dir {
            if is_valid_key(name) && !is_ro(name) && !is_persist(name) {
                self.refresh_key(known, name, changes);
            }
        } else if event.dir == self.ro_dir && is_valid_key(name) && is_ro(name) {
            self.refresh_key(known, name, changes);
        }
    }
}

/// Adds one directory's key files, those that `want` accepts, to `out`.
fn scan_dir(dir: &[u8], want: impl Fn(&[u8]) -> bool, out: &mut Map) {
    let Ok(entries) = std::fs::read_dir(as_path(dir)) else {
        return;
    };
    for entry in entries.flatten() {
        let name = entry.file_name();
        let key = name.as_bytes();
        let regular = || std::fs::metadata(entry.path()).is_ok_and(|about| about.is_file());
        if is_valid_key(key) && want(key) && regular() {
            let value = read_value_file(&[dir, b"/", key].concat());
            if !value.is_empty() {
                out.insert(key.to_vec(), value);
            }
        }
    }
}
