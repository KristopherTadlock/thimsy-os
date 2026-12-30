// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The launch cgroups (docs/linux/overlay.md 4.4, decision 11; SESSION-LAUNCH). Every launch gets
//!
//! ```text
//! /sys/fs/cgroup/thimsy/launch-<n>/          the launch: cgroup.kill here ends all of it
//!                                   stage/   thimsy-stage and the overlay it starts
//!                                   game/    the game and every helper it starts
//! ```
//!
//! on the cgroup v2 hierarchy. Where the kernel has the memory controller, stage/'s memory.swap.max is 0 (DECISIONS.md
//! CU-MEMORY): the stage and the Quick Menu are not put into compressed memory nor on the card, the game is. That file
//! stays root's. The other files used (cgroup.procs, cgroup.kill, cgroup.freeze, cgroup.events) are core files of every
//! non-root cgroup. cgroup.kill needs Linux 5.14; the v2 freezer (cgroup.freeze) 5.2. The kernel side is CONFIG_CGROUPS
//! (the v2 freezer and cgroup.kill have no option of their own): board/<family>/linux.d/cgroup.fragment.
//!
//! Delegation: when the launch runs as nano (OA-27's switch, the Launch module), game/ and its [`INTERFACE_FILES`] are
//! given to nano, so the stage (nano) can freeze and kill its game itself. The session puts each process into its
//! cgroup itself, as root, before it drops to nano ([`join_self`] in the child), so nano never needs write access to an
//! ancestor's cgroup.procs.
//!
//! Fake hardware (--fake-hw, the tests): the tree is plain directories under --root, made with the interface files the
//! kernel would provide (cgroup.events reads "populated 0"), and removed with their files. Nothing is mounted.
//!
//! A helper's own cgroup (SHADER-CUSTOM, the ShaderCompile module): <mount>/thimsy/<name>, beside the launches, made
//! for one run with memory.max when the kernel has the memory controller. That needs "+memory" in the root's and
//! thimsy/'s cgroup.subtree_control, which the session writes then. memory.swap.max is set to 0 with it, so swap does
//! not stretch the limit. Without the controller the helper's caller watches the process's RSS instead.
//!
//! Not per frame: every call here runs at a launch's start or end, at a sleep or a wake, or on the cleanup timer while
//! a launch's processes die.

use std::fs::{DirBuilder, OpenOptions};
use std::io::{self, Write};
use std::os::unix::fs::{DirBuilderExt, chown};

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::number::Pieces;
use thimsy_base::{path as as_path, show, sys as base};

use super::sys::{MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_RELATIME, mount_at};
use super::sysfs::text;

/// The files the kernel makes in every non-root cgroup that this code reads or writes. Under fake hardware they are
/// made by hand.
pub const INTERFACE_FILES: [&str; 6] = [
    "cgroup.procs",
    "cgroup.threads",
    "cgroup.subtree_control",
    "cgroup.kill",
    "cgroup.freeze",
    "cgroup.events",
];

/// cgroup.events: "populated 1\nfrozen 0\n".
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct CgroupEvents {
    pub populated: bool,
    pub frozen: bool,
}

/// The "<key> <number>" pairs of a cgroup file, up to the first that is none.
fn pairs(text: &[u8]) -> impl Iterator<Item = (&[u8], i64)> {
    let mut pieces = Pieces(text);
    std::iter::from_fn(move || Some((pieces.word()?, pieces.number()?)))
}

/// None when neither key is in the text.
pub fn parse_events(text: &[u8]) -> Option<CgroupEvents> {
    let mut events = None;
    for (key, value) in pairs(text) {
        match key {
            b"populated" => events.get_or_insert(CgroupEvents::default()).populated = value != 0,
            b"frozen" => events.get_or_insert(CgroupEvents::default()).frozen = value != 0,
            _ => {}
        }
    }
    events
}

/// "launch-<n>" to n, from 1 on; None for any other name.
pub fn launch_number(name: &[u8]) -> Option<i32> {
    let digits = name.strip_prefix(b"launch-")?;
    let value = digits.iter().try_fold(0, |n, c| {
        (c.is_ascii_digit() && n <= 100_000_000).then(|| n * 10 + i32::from(c - b'0'))
    });
    value.filter(|n| *n > 0)
}

/// "mkdir /x: Permission denied"
fn why(what: &str, path: &[u8], e: &io::Error) -> String {
    format!("{what} {}: {}", show(path), base::strerror(base::code(e)))
}

/// One write to a file that is there. O_TRUNC as a shell's "echo 1 >" does: kernfs ignores it; a fake tree's file is
/// replaced.
fn write_text(path: &[u8], value: &str) -> Result<(), String> {
    let mut file = OpenOptions::new()
        .write(true)
        .truncate(true)
        .open(as_path(path))
        .map_err(|e| why("open", path, &e))?;
    let written = loop {
        match file.write(value.as_bytes()) {
            Err(e) if base::code(&e) == base::EINTR => {}
            Ok(n) if n == value.len() => break Ok(()),
            Ok(_) => break Err(io::Error::from_raw_os_error(base::EIO)),
            Err(e) => break Err(e),
        }
    };
    written.map_err(|e| why("write", path, &e))
}

fn make_dir(path: &[u8]) -> io::Result<()> {
    DirBuilder::new().mode(0o755).create(as_path(path))
}

fn exists(path: &[u8]) -> bool {
    std::fs::metadata(as_path(path)).is_ok()
}

fn at(dir: &[u8], name: &str) -> Vec<u8> {
    text([dir, b"/", name.as_bytes()])
}

fn write_fake(path: &[u8], value: &str) -> Result<(), String> {
    let options = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    atomic_file::write(path, value.as_bytes(), &options).map_err(|e| e.to_string())
}

/// A fake cgroup's files, as the kernel would show them for an empty, thawed cgroup.
fn make_fake_files(dir: &[u8]) -> Result<(), String> {
    INTERFACE_FILES.iter().try_for_each(|file| {
        let text = match *file {
            "cgroup.freeze" => "0\n",
            "cgroup.events" => "populated 0\nfrozen 0\n",
            _ => "",
        };
        write_fake(&at(dir, file), text)
    })
}

fn remove_fake_dir(dir: &[u8]) {
    let _ = std::fs::remove_dir_all(as_path(dir));
}

/// rmdir; one that has gone already is fine.
fn remove_empty(dir: &[u8]) -> Result<(), String> {
    match std::fs::remove_dir(as_path(dir)) {
        Err(e) if base::code(&e) != base::ENOENT => Err(why("rmdir", dir, &e)),
        _ => Ok(()),
    }
}

#[derive(Clone, Debug)]
pub struct CgroupTree {
    mount: Vec<u8>,
    fake: bool,
}

impl CgroupTree {
    /// `mount`: the root, then "/sys/fs/cgroup". `fake`: --fake-hw (plain directories).
    pub fn new(mount: impl Into<Vec<u8>>, fake: bool) -> Self {
        Self {
            mount: mount.into(),
            fake,
        }
    }

    /// The hierarchy is cgroup v2 at the mount point; mounts it there when nothing is mounted (Thimsy Base's init
    /// mounts no cgroup). `mounts_file`: the root, then "/proc/self/mounts". An error when a cgroup v1 or other file
    /// system is there, or the mount fails. Fake: makes the directory.
    pub fn ensure_mounted(&self, mounts_file: &[u8]) -> Result<(), String> {
        if self.fake {
            return atomic_file::make_dirs(&self.mount, 0o755)
                .map_err(|e| why("mkdir", &self.mount, &e));
        }
        let mounts = atomic_file::read(mounts_file).unwrap_or_default();
        let kind_at = |line| {
            let mut pieces = Pieces(line);
            let _source = pieces.word()?;
            let here = pieces.word()? == self.mount;
            pieces.word().filter(|_| here)
        };
        // The last mount at the point wins (mounts stack).
        match mounts.rsplit(|c| *c == b'\n').find_map(kind_at) {
            Some(b"cgroup2") => Ok(()),
            Some(kind) => Err(format!(
                "{} holds a {} mount, not cgroup2 (a cgroup v1 layout?)",
                show(&self.mount),
                show(kind)
            )),
            None => {
                let flags = MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_RELATIME;
                mount_at(b"cgroup2", &self.mount, "cgroup2", flags, "")
                    .map_err(|e| why("mount cgroup2 on", &self.mount, &e))
            }
        }
    }

    /// <mount>/thimsy
    pub fn base(&self) -> Vec<u8> {
        at(&self.mount, "thimsy")
    }

    /// Makes it when it is missing.
    pub fn make_base(&self) -> Result<(), String> {
        let base = self.base();
        if as_path(&base).is_dir() {
            return Ok(());
        }
        match make_dir(&base) {
            Err(e) if base::code(&e) != base::EEXIST => return Err(why("mkdir", &base, &e)),
            _ => {}
        }
        if self.fake {
            make_fake_files(&base)?;
        }
        Ok(())
    }

    pub fn launch_dir(&self, n: i32) -> Vec<u8> {
        at(&self.base(), &format!("launch-{n}"))
    }

    pub fn stage_dir(&self, n: i32) -> Vec<u8> {
        at(&self.launch_dir(n), "stage")
    }

    pub fn game_dir(&self, n: i32) -> Vec<u8> {
        at(&self.launch_dir(n), "game")
    }

    /// Makes launch-<n>/{stage,game}. With `delegate_to`, gives game/ and its interface files to that user and group
    /// (not under fake). stage/ keeps out of the swap area. An error when a directory exists already or cannot be made;
    /// what was made is removed again.
    pub fn make_launch(&self, n: i32, delegate_to: Option<(u32, u32)>) -> Result<(), String> {
        self.make_base()?;
        let launch = self.launch_dir(n);
        if exists(&launch) {
            return Err(format!("{} exists already", show(&launch)));
        }
        let memory = self.memory_below_base();
        let made = self.fill_launch(n, delegate_to, memory);
        if made.is_err() {
            let _ = self.remove_launch(n);
        }
        made
    }

    fn fill_launch(
        &self,
        n: i32,
        delegate_to: Option<(u32, u32)>,
        memory: bool,
    ) -> Result<(), String> {
        let (launch, stage, game) = (self.launch_dir(n), self.stage_dir(n), self.game_dir(n));
        for dir in [&launch, &stage, &game] {
            make_dir(dir).map_err(|e| why("mkdir", dir, &e))?;
            if self.fake {
                make_fake_files(dir)?;
            }
        }
        // The Quick Menu answers at once, however long it was not opened: it stays in memory (CU-MEMORY).
        let swap = at(&stage, "memory.swap.max");
        if memory && self.fake {
            let _ = write_fake(&swap, "0");
        } else if memory && write_text(&at(&launch, "cgroup.subtree_control"), "+memory").is_ok() {
            let _ = write_text(&swap, "0"); // absent without swap
        }
        if let Some((uid, gid)) = delegate_to.filter(|_| !self.fake) {
            // Documentation/admin-guide/cgroup-v2.rst, "Delegation": the directory and these files.
            let files = INTERFACE_FILES.iter().map(|file| at(&game, file));
            std::iter::once(game.clone())
                .chain(files)
                .try_for_each(|path| chown(as_path(&path), Some(uid), Some(gid)))
                .map_err(|e| why("chown", &game, &e))?;
        }
        Ok(())
    }

    /// cgroup.kill: SIGKILL to every process in `dir` and below (5.14+). Fake: writes "1".
    pub fn kill(&self, dir: &[u8]) -> Result<(), String> {
        write_text(&at(dir, "cgroup.kill"), "1")
    }

    /// cgroup.freeze: freezes `dir` and below, or thaws it.
    pub fn freeze(&self, dir: &[u8], on: bool) -> Result<(), String> {
        write_text(&at(dir, "cgroup.freeze"), if on { "1" } else { "0" })?;
        if self.fake {
            // The kernel reports the frozen state in cgroup.events; the fake does it at once.
            let populated = self.events(dir).unwrap_or_default().populated;
            let text = format!("populated {}\nfrozen {}\n", populated as i32, on as i32);
            let _ = write_fake(&at(dir, "cgroup.events"), &text);
        }
        Ok(())
    }

    /// cgroup.events of `dir`; None when it cannot be read.
    pub fn events(&self, dir: &[u8]) -> Option<CgroupEvents> {
        parse_events(&atomic_file::read(&at(dir, "cgroup.events")).ok()?)
    }

    /// cgroup.procs of `dir` (this level only); empty when it cannot be read.
    pub fn procs(&self, dir: &[u8]) -> Vec<i32> {
        let text = atomic_file::read(&at(dir, "cgroup.procs")).unwrap_or_default();
        let mut pieces = Pieces(&text);
        std::iter::from_fn(|| pieces.number())
            .filter_map(|pid| i32::try_from(pid).ok().filter(|pid| *pid > 0))
            .collect()
    }

    /// Removes launch-<n> (game/, stage/, then itself). The kernel refuses while a process is in it: an error, and the
    /// tree stays. Fake: removes the files too.
    pub fn remove_launch(&self, n: i32) -> Result<(), String> {
        if self.fake {
            return self.remove_dir(&self.launch_dir(n));
        }
        remove_empty(&self.game_dir(n))?;
        remove_empty(&self.stage_dir(n))?;
        remove_empty(&self.launch_dir(n))
    }

    /// The n of every launch-<n>, ascending: left by an earlier session, or still dying.
    pub fn launches(&self) -> Vec<i32> {
        let Ok(entries) = std::fs::read_dir(as_path(&self.base())) else {
            return Vec::new();
        };
        let mut out: Vec<_> = entries
            .map_while(Result::ok)
            .filter_map(|entry| launch_number(entry.file_name().as_encoded_bytes()))
            .collect();
        out.sort_unstable();
        out
    }

    /// A cgroup outside the launches (`name` is not launch-<n>).
    pub fn helper_dir(&self, name: &str) -> Vec<u8> {
        at(&self.base(), name)
    }

    /// Makes helper_dir(name) (an old one, empty, is removed first) with memory.max = `memory_max` bytes when the
    /// memory controller is there, and says whether that was set. An error when the directory cannot be made. Fake: the
    /// controller is there when <mount>/cgroup.controllers names memory; memory.max and memory.events ("oom_kill 0")
    /// are made as files.
    pub fn make_helper(&self, name: &str, memory_max: u64) -> Result<bool, String> {
        if name.is_empty() || name.contains('/') || launch_number(name.as_bytes()).is_some() {
            return Err(format!("bad helper cgroup name {name}"));
        }
        self.make_base()?;
        let dir = self.helper_dir(name);
        if exists(&dir) {
            self.remove_dir(&dir)?;
        }
        let memory = self.memory_below_base();
        make_dir(&dir).map_err(|e| why("mkdir", &dir, &e))?;
        let limit = at(&dir, "memory.max");
        if self.fake {
            let made = make_fake_files(&dir)
                .and_then(|()| write_fake(&at(&dir, "memory.events"), "oom_kill 0\n"))
                .and_then(|()| write_fake(&limit, "max\n"));
            if made.is_err() {
                remove_fake_dir(&dir);
            }
            made?;
        }
        if !memory {
            return Ok(false);
        }
        let limited = write_text(&limit, &memory_max.to_string()).is_ok();
        if !self.fake {
            let _ = write_text(&at(&dir, "memory.swap.max"), "0"); // absent without swap
        }
        Ok(limited)
    }

    /// memory.events' oom_kill count of `dir`; None when it cannot be read.
    pub fn oom_kills(&self, dir: &[u8]) -> Option<i64> {
        let text = atomic_file::read(&at(dir, "memory.events")).ok()?;
        pairs(&text)
            .find(|(key, _)| *key == b"oom_kill")
            .map(|(_, count)| count)
    }

    /// Removes one cgroup without children (fake: with its files).
    pub fn remove_dir(&self, dir: &[u8]) -> Result<(), String> {
        if self.fake {
            remove_fake_dir(dir);
        } else {
            remove_empty(dir)?;
        }
        if exists(dir) {
            return Err(format!("cannot remove {}", show(dir)));
        }
        Ok(())
    }

    /// Turns the memory controller on for base()'s children; false when there is none.
    fn memory_below_base(&self) -> bool {
        let controllers = atomic_file::read(&at(&self.mount, "cgroup.controllers"));
        let controllers = controllers.unwrap_or_default();
        let mut pieces = Pieces(&controllers);
        if !std::iter::from_fn(|| pieces.word()).any(|word| word == b"memory") {
            return false;
        }
        // Either may hold +memory already; a second write of it is accepted.
        let turn_on =
            |dir: &[u8]| write_text(&at(dir, "cgroup.subtree_control"), "+memory").is_ok();
        self.fake || turn_on(&self.mount) && turn_on(&self.base())
    }
}

/// In a forked child before exec, as root: moves the calling process into the cgroup with this cgroup.procs.
pub fn join_self(procs_path: &[u8]) -> io::Result<()> {
    write_procs(procs_path, "0")
}

/// Moves a process into `dir` from outside, as root. ESRCH when it has ended.
pub fn move_in(dir: &[u8], pid: i32) -> io::Result<()> {
    write_procs(&at(dir, "cgroup.procs"), &pid.to_string())
}

fn write_procs(path: &[u8], text: &str) -> io::Result<()> {
    let mut file = OpenOptions::new()
        .write(true)
        .truncate(true)
        .open(as_path(path))?;
    file.write_all(text.as_bytes())
}
