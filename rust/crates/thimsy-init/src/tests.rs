// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The tests, and a root folder of their own for each.

mod card;
mod first_boot;
mod library;
mod shell;
mod ssh_gate;
mod ssh_passwd;

use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicU32, Ordering};

use crate::Root;

/// A folder that goes with the test: `root` in it is the device's root, `tools` its tools.
pub struct World(PathBuf);

impl World {
    pub fn new(name: &str) -> Self {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let number = NEXT.fetch_add(1, Ordering::Relaxed);
        let name = format!("thimsy-init-{name}-{}-{number}", std::process::id());
        let folder = std::env::temp_dir().join(name);
        for part in ["root", "tools"] {
            std::fs::create_dir_all(folder.join(part)).unwrap();
        }
        Self(folder)
    }

    pub fn tools(&self) -> PathBuf {
        self.0.join("tools")
    }

    pub fn root(&self) -> Root {
        Root::at(&self.0.join("root"), Some(&self.tools()))
    }

    pub fn path(&self, path: &str) -> PathBuf {
        self.root().path(path)
    }

    pub fn write(&self, path: &str, text: impl AsRef<[u8]>) {
        let path = self.path(path);
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        std::fs::write(path, text).unwrap();
    }

    pub fn folder(&self, path: &str) {
        std::fs::create_dir_all(self.path(path)).unwrap();
    }

    /// The file's text; "" when there is none.
    pub fn read(&self, path: &str) -> String {
        let bytes = std::fs::read(self.path(path)).unwrap_or_default();
        String::from_utf8_lossy(&bytes).into_owned()
    }

    /// A shell script in the place of a tool.
    pub fn tool(&self, name: &str, script: &str) {
        make_script(&self.tools().join(name), script);
    }
}

impl Drop for World {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

/// Written by another process: a test beside this one that forks meanwhile would hold a file of this one's open for
/// writing, and the kernel does not run such a file (ETXTBSY).
pub fn make_script(path: &Path, script: &str) {
    let made = Command::new("sh")
        .args([
            "-c",
            r#"printf '#!/bin/sh\n%s\n' "$2" > "$1" && chmod 755 "$1""#,
            "sh",
        ])
        .args([path.as_os_str(), script.as_ref()])
        .status();
    assert!(made.unwrap().success());
}

/// Numbers that are the same on every run (xorshift64*).
pub struct Random(pub u64);

impl Random {
    pub fn below(&mut self, limit: usize) -> usize {
        self.0 ^= self.0 >> 12;
        self.0 ^= self.0 << 25;
        self.0 ^= self.0 >> 27;
        (self.0.wrapping_mul(0x2545_f491_4f6c_dd1d) >> 33) as usize % limit
    }

    pub fn pick<'a, T: ?Sized>(&mut self, from: &[&'a T]) -> &'a T {
        from[self.below(from.len())]
    }
}
