// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The programs of the swap file's guest test (linux/tests/qemu/swap_guest.py; DECISIONS.md CU-MEMORY):
//!
//! ```text
//!   fill MB DIR     takes that much memory, half of each page noise and half known text, then waits for files in DIR:
//!                   "check" (reads all of it: the answer is in "checked"), "half" (gives half back), "end"
//!   try PATH UID    what a user can do with the folder at PATH and its file
//!   view FROM AT DIR   a launch's view of the drive, kept until DIR/end; for each DIR/go it writes to DIR/seen what a
//!                   game sees there, and one with a user namespace of its own that tries to take the cover off
//!   bind FROM AT    a USB slot's view
//!   attrs PATH      exFAT's attributes
//!   watch SECONDS   every so often, the free memory and where each program waits
//! ```
//!
//! "attempt PATH" and "inside PATH" are what "try" and "view" run as another user.

#![deny(unsafe_code)]

#[allow(unsafe_code)]
mod calls;

use std::ffi::{OsStr, OsString};
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::OpenOptionsExt;
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::{Command, ExitCode};
use std::time::Duration;

use thimsy_base::sys::{code, effective_ids, strerror};
use thimsy_swap::cover::FOLDER;

const PAGE: usize = 4096;
/// What the search of the raw card looks for (swap_guest.py's KNOWN).
const KNOWN: &str = "THIMSY-KNOWN-TEXT-";
/// Nobody's: what a game may do it may do too.
const GAME: u32 = 10_001;
const A_MOMENT: Duration = Duration::from_millis(100);

fn say(path: &Path, text: &str) {
    let part = path.with_extension("new");
    let _ = fs::write(&part, text).and_then(|()| fs::rename(&part, path));
}

/// Whether the file was there; it is gone then.
fn asked(path: &Path) -> bool {
    fs::remove_file(path).is_ok()
}

// ---- fill ----

fn page(n: usize, out: &mut [u8]) {
    let mut s = (n as u64)
        .wrapping_mul(0x9E37_79B9_7F4A_7C15)
        .wrapping_add(1);
    let (noise, text) = out.split_at_mut(PAGE / 2);
    for word in noise.chunks_exact_mut(8) {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        word.copy_from_slice(&s.to_ne_bytes());
    }
    let line = format!("{KNOWN}{n:014}");
    for piece in text.chunks_exact_mut(line.len()) {
        piece.copy_from_slice(line.as_bytes());
    }
}

fn fill(megabytes: usize, dir: &Path) {
    let pages = megabytes * 256;
    // Two pieces, so that one can be given back. Each is a mapping of its own at this size.
    let half = pages / 2;
    let mut pieces = [
        (0, vec![0; half * PAGE]),
        (half, vec![0; (pages - half) * PAGE]),
    ];
    for (from, memory) in &mut pieces {
        for (i, out) in memory.chunks_exact_mut(PAGE).enumerate() {
            page(*from + i, out);
        }
    }
    say(&dir.join("ready"), "yes\n");
    while !dir.join("end").exists() {
        if asked(&dir.join("check")) {
            let mut want = [0; PAGE];
            let mut bad = 0;
            for (from, memory) in &pieces {
                for (i, held) in memory.chunks_exact(PAGE).enumerate() {
                    page(from + i, &mut want);
                    bad += usize::from(held != want);
                }
            }
            let answer = if bad == 0 {
                "good\n".into()
            } else {
                format!("bad {bad}\n")
            };
            say(&dir.join("checked"), &answer);
        }
        if asked(&dir.join("half")) {
            pieces[0].1 = vec![];
            say(&dir.join("halved"), "yes\n");
        }
        std::thread::sleep(A_MOMENT);
    }
}

// ---- What a user can do ----

fn result(what: &str, ok: bool) -> String {
    format!("{what}{}", if ok { "=YES " } else { "=no " })
}

/// Every way at the folder and its file, one after the other.
fn attempt(path: &Path) -> String {
    let file = path.join("pages");
    let mut out = result(
        "list",
        fs::read_dir(path).is_ok_and(|names| names.count() > 0),
    );
    out += &result("read", File::open(&file).is_ok());
    out += &result("write", OpenOptions::new().write(true).open(&file).is_ok());
    let mine = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .open(path.join("mine"));
    out += &result("make", mine.is_ok());
    let mut other = path.as_os_str().to_owned();
    other.push("-2");
    out += &result("rename", fs::rename(path, other).is_ok());
    out += &result("delete", fs::remove_file(&file).is_ok());
    out += &result("rmdir", fs::remove_dir(path).is_ok());
    for device in [
        "/dev/zram0",
        "/dev/loop0",
        "/dev/dm-0",
        "/dev/dm-1",
        "/dev/mapper/control",
        "/dev/vda",
    ] {
        if File::open(device).is_ok() {
            out += &format!("device{device}=YES ");
        }
    }
    out + "\n"
}

/// A game may make a user namespace, be root in it and have mounts of its own.
fn from_inside(path: &Path) -> String {
    let (uid, _) = effective_ids();
    if let Err(e) = calls::own_namespaces() {
        return format!("no namespace: {}\n", strerror(e));
    }
    let _ = fs::write("/proc/self/uid_map", format!("0 {uid} 1"));
    let mut out = result("umount", calls::unmount(path, 0).is_ok());
    out += &result("detach", calls::unmount(path, calls::MNT_DETACH).is_ok());
    let again = Path::new("/tmp/again");
    let _ = fs::create_dir(again);
    let drive = path.parent().unwrap_or(path);
    out += &result("bind-without", calls::bind(drive, again).is_ok());
    out + &attempt(path)
}

/// What this program answers to `verb` as another user.
fn as_user(uid: u32, verb: &str, path: &Path) -> String {
    let answer = Command::new("/proc/self/exe")
        .arg(verb)
        .arg(path)
        .uid(uid)
        .gid(uid)
        .output();
    match answer {
        Ok(answer) if !answer.stdout.is_empty() => {
            String::from_utf8_lossy(&answer.stdout).into_owned()
        }
        _ => "no answer\n".into(),
    }
}

// ---- A launch's view and a USB slot's ----
// As the session makes them: a copy of the drive's mount with what is mounted on it, which follows the original, so a
// cover that comes later is on it too (thimsy-session's LaunchViews).

/// The copy, not attached yet.
fn view_of(drive: &Path) -> Result<File, i32> {
    let tree = calls::copy_with_mounts(&calls::folder(drive)?)?;
    calls::follow_original(&tree)?;
    Ok(tree)
}

fn bind(drive: &Path, at: &Path) -> Result<(), i32> {
    calls::attach(&view_of(drive)?, &calls::folder(at)?)
}

fn view(drive: &Path, at: &Path, dir: &Path) -> Result<(), i32> {
    // The copy is made before, and attached in the launch's own namespace.
    let made = view_of(drive).and_then(|tree| {
        calls::own_mounts()?;
        calls::unmount(at, calls::MNT_DETACH | calls::UMOUNT_NOFOLLOW)?;
        calls::attach(&tree, &calls::folder(at)?)
    });
    let answer = made.map_or_else(|e| format!("failed: {}\n", strerror(e)), |()| "ok\n".into());
    say(&dir.join("view"), &answer);
    made?;
    let path = at.join(FOLDER);
    while !dir.join("end").exists() {
        if asked(&dir.join("go")) {
            let (game, inside) = (
                as_user(GAME, "attempt", &path),
                as_user(GAME, "inside", &path),
            );
            say(&dir.join("seen"), &format!("game: {game}inside: {inside}"));
        }
        std::thread::sleep(A_MOMENT);
    }
    Ok(())
}

// ---- watch ----

fn whole(path: impl AsRef<Path>) -> Vec<u8> {
    let mut text = vec![];
    let _ = File::open(path).and_then(|mut file| file.read_to_end(&mut text));
    text
}

/// A program that does not just sleep: its name, its state and where in the kernel it is.
fn waiting(process: &Path) -> Option<Vec<u8>> {
    let mut stat = whole(process.join("stat"));
    let end = stat.iter().rposition(|c| *c == b')')?;
    let state = *stat.get(end + 2)?;
    let of_the_kernel = whole(process.join("cmdline")).is_empty();
    if state == b'Z' || (of_the_kernel && matches!(state, b'S' | b'I')) {
        return None;
    }
    stat.truncate(end + 3);
    Some([stat, b"\n".to_vec(), whole(process.join("stack"))].concat())
}

/// Not zram's own statistics: they wait until a write to the card is over.
fn watch(every: Duration) -> std::io::Result<()> {
    calls::lock_memory();
    let me = OsString::from(std::process::id().to_string());
    loop {
        let mut out = b"WATCH ".to_vec();
        out.extend(whole("/proc/uptime"));
        out.extend(whole("/proc/meminfo").iter().take(84));
        for file in [
            "/proc/pressure/memory",
            "/proc/pressure/io",
            "/sys/block/vda/stat",
        ] {
            out.extend(whole(file));
        }
        let is_process = |name: &OsStr| name.as_bytes()[0].is_ascii_digit() && name != me;
        for entry in fs::read_dir("/proc")?
            .flatten()
            .filter(|e| is_process(&e.file_name()))
        {
            out.extend(waiting(&entry.path()).unwrap_or_default());
        }
        std::io::stdout().write_all(&out)?;
        std::thread::sleep(every);
    }
}

// ---- The command ----

fn attributes(path: &Path) -> Result<&'static str, i32> {
    let file = File::open(path).map_err(|e| code(&e))?;
    let both = calls::exfat_attributes(&file)? & 6 == 6;
    Ok(if both { "hidden system" } else { "plain" })
}

fn main() -> ExitCode {
    let args: Vec<PathBuf> = std::env::args_os().skip(1).map(PathBuf::from).collect();
    let words: Vec<&str> = args.iter().map(|arg| arg.to_str().unwrap_or("")).collect();
    let number = |i: usize| words[i].parse::<u32>().unwrap_or(0);
    let mut said = String::new();
    let outcome = match words[..] {
        ["fill", _, _] => {
            fill(number(1) as usize, &args[2]);
            Ok(())
        }
        ["watch", _] => watch(Duration::from_secs(number(1).into())).map_err(|e| code(&e)),
        ["try", _, _] => {
            said = as_user(number(2), "attempt", &args[1]);
            Ok(())
        }
        ["attempt", _] => {
            said = attempt(&args[1]);
            Ok(())
        }
        ["inside", _] => {
            said = from_inside(&args[1]);
            Ok(())
        }
        ["bind", _, _] => {
            let outcome = bind(&args[1], &args[2]);
            said = outcome.map_or_else(strerror, |()| "ok".into()) + "\n";
            outcome
        }
        ["attrs", _] => {
            let outcome = attributes(&args[1]);
            said = outcome.map_or_else(strerror, str::to_owned) + "\n";
            outcome.map(drop)
        }
        ["view", _, _, _] => view(&args[1], &args[2], &args[3]),
        _ => {
            eprintln!("guest: unknown command");
            return ExitCode::from(2);
        }
    };
    let _ = std::io::stdout().write_all(said.as_bytes());
    if outcome.is_ok() {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}
