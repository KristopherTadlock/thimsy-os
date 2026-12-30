// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! thimsy-sharefs against real servers (tests/run.sh rust): the backends and the file system over them, with Apache
//! (mod_dav) and ProFTPD, the latter once as it is and once without MLSD, for the servers that only know LIST. Each case
//! starts its own server as the user who runs the test, on a free port of 127.0.0.1, with a config, a made-up sign-in
//! and files in a temporary folder of its own, and stops it when the case ends, whatever happened (share.rs).
//!
//! Ubuntu: apache2-bin and proftpd-core (scripts/ci_host_libraries.sh). Without them the cases do nothing; with
//! THIMSY_NEED_SHARE_SERVERS=1, as on GitHub, they fail instead.
//!
//! What these two never answer (a proxy between, a DELETE done in part) comes from a WebDAV server of the test's own that
//! says what the case wrote down for it (scripted.rs). The two together, Apache over https, show what a redirect between
//! http and https comes to (its certificate: the openssl program).

mod answers;
mod links;
mod scripted;
mod servers;
mod share;

use std::cell::RefCell;
use std::env;
use std::fs::File;
use std::io::Write;
use std::os::unix::ffi::OsStrExt;
use std::path::Path;
use std::rc::Rc;
use std::sync::Once;

use crate::core::backend::{Backend, Space, Unreached, Upload};
use crate::core::fs_core::{FsCore, FsOptions, System};
use crate::core::options::Options;
use crate::core::types::{Entry, Result};
use share::Share;

/// Made up for this test.
const USER: &str = "player";
const PASSWORD: &str = "s3cret w#rd%";

/// A backend, for a test to use beside a file system over the same one.
#[derive(Clone)]
struct Client(Rc<RefCell<Box<dyn Backend>>>);

impl Backend for Client {
    fn probe(&mut self) -> std::result::Result<(), Unreached> {
        self.0.borrow_mut().probe()
    }
    fn stat(&mut self, path: &[u8]) -> Result<Entry> {
        self.0.borrow_mut().stat(path)
    }
    fn list(&mut self, dir: &[u8]) -> Result<Vec<Entry>> {
        self.0.borrow_mut().list(dir)
    }
    fn read(&mut self, path: &[u8], off: u64, len: usize) -> Result<Vec<u8>> {
        self.0.borrow_mut().read(path, off, len)
    }
    fn upload(&mut self, path: &[u8], u: Upload) -> Result<()> {
        self.0.borrow_mut().upload(path, u)
    }
    fn make_dir(&mut self, path: &[u8]) -> Result<()> {
        self.0.borrow_mut().make_dir(path)
    }
    fn remove_file(&mut self, path: &[u8]) -> Result<()> {
        self.0.borrow_mut().remove_file(path)
    }
    fn remove_dir(&mut self, path: &[u8]) -> Result<()> {
        self.0.borrow_mut().remove_dir(path)
    }
    fn rename(&mut self, from: &[u8], to: &[u8], dir: bool, replace: bool) -> Result<()> {
        self.0.borrow_mut().rename(from, to, dir, replace)
    }
    fn space(&mut self) -> Option<Space> {
        self.0.borrow_mut().space()
    }
}

/// A test's servers are on this computer: no proxy that the environment names is in the way.
fn no_proxy() {
    static ONCE: Once = Once::new();
    ONCE.call_once(|| {
        // SAFETY: what reads the environment without std's lock is curl alone, which is not called before this.
        unsafe { env::set_var("no_proxy", "*") }
    });
}

impl Client {
    fn new(o: Options) -> Self {
        no_proxy();
        Self(Rc::new(RefCell::new(super::backend(Rc::new(o)))))
    }

    fn of(s: &Share) -> Self {
        Self::new(s.options())
    }

    /// One that the server answered.
    fn signed_in(s: &Share) -> Self {
        let mut c = Self::of(s);
        assert_eq!(c.probed(), "");
        c
    }

    /// The probe's error as Nano names it, "" for none.
    fn probed(&mut self) -> &'static str {
        self.probe().err().map_or("", |u| u.error.key())
    }

    fn list_of(&mut self, dir: &str) -> Vec<Entry> {
        self.list(dir.as_bytes()).expect(dir)
    }

    fn part(&mut self, path: &str, off: u64, len: usize) -> Vec<u8> {
        self.read(path.as_bytes(), off, len).expect(path)
    }

    fn whole(&mut self, path: &str) -> Vec<u8> {
        self.part(path, 0, 1 << 20)
    }

    fn store(&mut self, path: &str, data: &[u8], keep_old: bool) -> Result<()> {
        let mut file = temporary_file();
        file.write_all(data).unwrap();
        let u = Upload {
            file: &file,
            size: data.len() as u64,
            keep_old,
            content: 0,
        };
        self.upload(path.as_bytes(), u)
    }

    fn move_to(&mut self, from: &str, to: &str, dir: bool, replace: bool) -> Result<()> {
        self.rename(from.as_bytes(), to.as_bytes(), dir, replace)
    }

    /// The file system over it.
    fn fs(&self, spool: &Path) -> FsCore {
        let options = FsOptions {
            read_only: false,
            spool_dir: spool.as_os_str().as_bytes().to_vec(),
            uid: 0,
            gid: 0,
        };
        FsCore::new(Box::new(self.clone()), options, Box::new(System))
    }
}

fn temporary_file() -> File {
    let dir = env::temp_dir();
    thimsy_base::sys::unlinked_file(dir.as_os_str().as_bytes(), "thimsy-upload-").unwrap()
}

fn probed(o: Options) -> &'static str {
    Client::new(o).probed()
}

/// Content in which no two parts are alike, so a wrong offset shows.
fn content(size: usize) -> Vec<u8> {
    (0..size).map(|i| (i * 31 + i / 251) as u8).collect()
}

fn names_of(entries: &[Entry]) -> Vec<&str> {
    let mut names: Vec<_> = entries
        .iter()
        .map(|e| str::from_utf8(&e.name).unwrap())
        .collect();
    names.sort_unstable();
    names
}

fn find<'a>(entries: &'a [Entry], name: &str) -> &'a Entry {
    let found = entries.iter().find(|e| e.name == name.as_bytes());
    found.unwrap_or_else(|| panic!("no {name}"))
}
