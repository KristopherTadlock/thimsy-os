// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the tests share.

use std::time::{Duration, Instant};

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::uevent::Uevent;

use crate::core::bytes::parent;

/// A folder that is removed when it is dropped.
pub struct TempDir(Vec<u8>);

impl Default for TempDir {
    fn default() -> Self {
        static COUNT: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0);
        let number = COUNT.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        let name = format!("thimsy-session-test-{}-{number}", std::process::id());
        let path = std::env::temp_dir().join(name);
        let _ = std::fs::remove_dir_all(&path);
        std::fs::create_dir_all(&path).expect("a folder for a test");
        Self(path.into_os_string().into_encoded_bytes())
    }
}

impl TempDir {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn path(&self) -> &[u8] {
        &self.0
    }

    /// The folder's path with something after it.
    pub fn at(&self, name: impl AsRef<[u8]>) -> Vec<u8> {
        [&self.0, name.as_ref()].concat()
    }

    /// Writes a file under it, its folders made.
    pub fn write(&self, name: &str, text: impl AsRef<[u8]>) {
        write(&self.at(name), text.as_ref());
    }

    /// A file's bytes; empty when it cannot be read.
    pub fn read(&self, name: &str) -> Vec<u8> {
        atomic_file::read(&self.at(name)).unwrap_or_default()
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(thimsy_base::path(&self.0));
    }
}

/// Whether `closed` comes true within a second. What a test has closed is open a moment longer in a child that another
/// test forks just then, which has a copy of every descriptor until its exec.
pub fn closed_soon(mut closed: impl FnMut() -> bool) -> bool {
    let deadline = Instant::now() + Duration::from_secs(1);
    while !closed() {
        if Instant::now() >= deadline {
            return false;
        }
        std::thread::sleep(Duration::from_millis(2));
    }
    true
}

fn write(path: &[u8], text: &[u8]) {
    atomic_file::make_dirs(parent(path), 0o755).expect("a file's folders");
    let options = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    atomic_file::write(path, text, &options).expect("a file for a test");
}

/// Runs `f` while every file that is about to be written under `folder` is told to `hook` (by its temporary name,
/// before the rename). There is one such hook in a process, so tests with one wait for each other.
pub fn with_write_hook<R>(
    folder: &TempDir,
    hook: impl Fn(&[u8]) + Send + Sync + 'static,
    f: impl FnOnce() -> R,
) -> R {
    static ONE: std::sync::Mutex<()> = std::sync::Mutex::new(());
    let one = ONE.lock().unwrap_or_else(|failed| failed.into_inner());
    let folder = folder.at("/");
    atomic_file::set_test_hook(Some(std::sync::Arc::new(move |temp: &[u8]| {
        if temp.starts_with(&folder) {
            hook(temp);
        }
    })));
    let result = f();
    atomic_file::set_test_hook(None);
    drop(one);
    result
}

/// Bytes as text, for comparisons.
pub fn text(bytes: impl AsRef<[u8]>) -> String {
    String::from_utf8_lossy(bytes.as_ref()).into_owned()
}

/// Text in lowercase hex, as Nano stores a share's password.
pub fn hex(text: &str) -> String {
    text.bytes().map(|c| format!("{c:02x}")).collect()
}

/// A uevent with an action and a subsystem, and more "KEY=VALUE" entries.
pub fn uevent(action: &str, subsystem: &str, more: &[&str]) -> Uevent {
    let mut message =
        format!("{action}@/devices/fake/x\0ACTION={action}\0DEVPATH=/devices/fake/x\0");
    message += &format!("SUBSYSTEM={subsystem}\0");
    for entry in more {
        message += &format!("{entry}\0");
    }
    thimsy_base::uevent::parse(message.as_bytes()).expect("a uevent")
}
