// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-ssh-passwd: root's SSH password (decision OA-3; linux/docs/init.md has the details).
//!
//! ```text
//! thimsy-ssh-passwd            asks twice on the terminal, without echo
//! thimsy-ssh-passwd --stdin    reads one line from stdin (for programs)
//! thimsy-ssh-passwd --default  forgets it: "thimsy" again in dev images; in release images no password at all: only a
//!                              key logs in (D50ssh)
//! ```
//!
//! Exit status: 0 done, 2 usage, 3 the published password on a release image (Nano then says to choose another;
//! thimsy-session's debug module), 1 any other failure.
//!
//! Only the hash is kept: BusyBox "cryptpw -m sha512" (the password goes to it on a pipe, never on a command line),
//! written 0600 to /storage/.config/thimsy/ssh/root.hash on the data partition, through a temporary file and a rename,
//! so updates keep it and a power cut leaves the old hash or the new one. Only that file and its folder are synced: a
//! plain "sync" also waits for a copy to a slow card and for a drive that no longer answers, and Nano waits 30 s for
//! this. If SSH is running, "D50ssh password" puts it into /etc/shadow at once; otherwise D50ssh reads it when SSH next
//! starts.

use std::fs::{DirBuilder, File, Permissions};
use std::hint::black_box;
use std::io::{self, IsTerminal, Write};
use std::os::fd::{AsRawFd, BorrowedFd};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{DirBuilderExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::process::{self, SignalSet};
use thimsy_base::sys::{self, PollFd};

use crate::Root;
use crate::root::{is_executable, is_own_folder};
use crate::values::whole_lines;

const D50SSH: &str = "/etc/init.d/deferred/D50ssh";
const USAGE: &str = "usage: thimsy-ssh-passwd [--stdin | --default]";
/// The longest password, in bytes: dropbear refuses every login with more (DROPBEAR_MAX_PASSWORD_LEN). Kept, such a
/// password would only replace one that works. Nano has the same limit (platform/linux/Debug.cpp).
const MOST: usize = 100;
/// The exit status that says that the password is the published one.
const PUBLIC: u8 = 3;

/// Why nothing, or not all, was done, and the exit status for it.
#[derive(Debug, PartialEq, Eq)]
pub struct Refusal {
    pub status: u8,
    pub why: String,
}

impl<T: Into<String>> From<T> for Refusal {
    fn from(why: T) -> Self {
        Self {
            status: 1,
            why: why.into(),
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Mode {
    Ask,
    Stdin,
    Default,
}

/// None is a usage error.
pub fn parse(args: &[Vec<u8>]) -> Option<Mode> {
    match args {
        [] => Some(Mode::Ask),
        [only] => match &only[..] {
            b"" => Some(Mode::Ask),
            b"--stdin" => Some(Mode::Stdin),
            b"--default" => Some(Mode::Default),
            _ => None,
        },
        _ => None,
    }
}

/// The exit status, after a line on stdout or stderr.
pub fn run(root: &Root, args: &[Vec<u8>]) -> u8 {
    let Some(mode) = parse(args) else {
        eprintln!("{USAGE}");
        return 2;
    };
    // Nobody else reads the password out of this program.
    sys::keep_memory_private();
    // A cryptpw that ends before it has read the password is an error to report, not this program's end.
    process::ignore(process::SIGPIPE);
    match change(root, mode, io::stdin().lock()) {
        Ok(done) => {
            let _ = writeln!(io::stdout(), "{done}");
            0
        }
        Err(refusal) => {
            let _ = writeln!(io::stderr(), "thimsy-ssh-passwd: {}", refusal.why);
            refusal.status
        }
    }
}

/// What was done, or why it was not.
pub fn change(
    root: &Root,
    mode: Mode,
    input: impl std::os::fd::AsFd,
) -> Result<&'static str, Refusal> {
    let input = input.as_fd();
    let password = match mode {
        Mode::Default => return Ok(forget(root)?),
        Mode::Stdin => from_program(input)?,
        Mode::Ask => from_terminal(input)?,
    };
    if password.0.is_empty() {
        return Err("the password is empty; nothing changed".into());
    }
    if password.0.len() > MOST {
        return Err(format!(
            "the password is longer than the {MOST} bytes SSH takes; nothing changed"
        )
        .into());
    }
    // cryptpw takes a line up to a CR or a NUL: root would have another password than this one, or none.
    if password.0.iter().any(|c| matches!(c, b'\r' | b'\0')) {
        return Err("the password has a carriage return or a NUL in it; nothing changed".into());
    }
    if is_public(root, &password)? {
        if !root.is_dev() {
            return Err(Refusal {
                status: PUBLIC,
                why: "that password is public: choose another; nothing changed".into(),
            });
        }
        return Ok(forget(root)?);
    }
    let hash = crypt(root, &password, None)?;
    drop(password);
    let _lock = store(root, &hash)?;
    apply(root)?;
    Ok("SSH password changed")
}

/// An error in C's words.
fn why(error: &io::Error) -> String {
    sys::strerror(sys::code(error))
}

/// A password in this program's memory. What held it is overwritten when it goes, and it cannot be printed.
struct Secret(Vec<u8>);

impl Drop for Secret {
    fn drop(&mut self) {
        self.0.fill(0);
        // Or the compiler would leave the writes out, as nothing reads them.
        black_box(&mut self.0);
    }
}

/// One line, without its end, and whether it had one. Of one that is too long, all is read, so that nothing of it is
/// left on the terminal for the shell, and just enough kept to tell. Read a byte at a time: what follows the line is
/// not this program's.
fn read_line(input: BorrowedFd, wait: impl Fn() -> bool) -> Result<(Secret, bool), String> {
    // Room for all of it from the start: a Vec that grows leaves copies behind.
    let mut line = Secret(Vec::with_capacity(MOST + 1));
    loop {
        let mut byte = [0];
        if !wait() {
            return Err("interrupted; nothing changed".into());
        }
        match sys::read_some(input.as_raw_fd(), &mut byte) {
            Ok(0) => return Ok((line, false)),
            Ok(_) if byte[0] == b'\n' => return Ok((line, true)),
            Ok(_) if line.0.len() <= MOST => line.0.push(byte[0]),
            Ok(_) => {}
            Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
            Err(e) => return Err(format!("could not read the password: {}", why(&e))),
        }
    }
}

fn from_program(input: BorrowedFd) -> Result<Secret, String> {
    match read_line(input, || true)? {
        (line, false) if line.0.is_empty() => Err("no password on stdin".into()),
        (line, _) => Ok(line),
    }
}

/// The terminal without echo, until this goes.
struct Silence;

impl Silence {
    fn new() -> Self {
        stty("-echo");
        Self
    }
}

impl Drop for Silence {
    fn drop(&mut self) {
        stty("echo");
    }
}

fn stty(setting: &str) {
    let _ = Command::new("stty")
        .arg(setting)
        .stderr(Stdio::null())
        .status();
}

fn from_terminal(input: BorrowedFd) -> Result<Secret, String> {
    if !input.is_terminal() {
        return Err("stdin is not a terminal: use --stdin".into());
    }
    // A signal is waited for beside the terminal, so that none leaves it without echo.
    let signals = SignalSet::new(&[process::SIGINT, process::SIGTERM, process::SIGHUP]);
    let before = signals.block();
    let fd = signals
        .descriptor()
        .map_err(|e| format!("could not wait for signals: {}", why(&e)))?;
    let wait = || {
        let ready = |fd| PollFd {
            fd,
            events: sys::POLLIN,
            revents: 0,
        };
        let mut fds = [ready(input.as_raw_fd()), ready(fd.as_raw_fd())];
        sys::poll_fds(&mut fds, -1).is_ok() && fds[1].revents == 0
    };
    let ask = |prompt: &str| {
        let _ = write!(io::stderr(), "{prompt}");
        let silence = Silence::new();
        let line = read_line(input, wait);
        drop(silence);
        let _ = writeln!(io::stderr());
        match line? {
            (line, true) => Ok(line),
            (_, false) => Err("no password".to_owned()),
        }
    };
    let password = ask("New SSH password for root: ")?;
    let again = ask("Again: ")?;
    before.set();
    if password.0 != again.0 {
        return Err("the two passwords differ; nothing changed".into());
    }
    Ok(password)
}

/// The salt of a SHA-512 crypt(3) hash, "$6$SALT$...". None for what is no such hash, or could end a field or a line of
/// /etc/shadow.
fn salt_of(hash: &[u8]) -> Option<&str> {
    let legal = |c: &u8| c.is_ascii_alphanumeric() || b"./$=".contains(c);
    let (salt, digest) = std::str::from_utf8(hash)
        .ok()?
        .strip_prefix("$6$")?
        .split_once('$')?;
    (!salt.is_empty() && !digest.is_empty() && hash.iter().all(legal)).then_some(salt)
}

/// Whether this is the dev images' default, which everybody knows. A release image never takes it, and a dev image
/// keeps no hash for it: under a new salt no later release image could tell it from a password of the user's own, and
/// updates keep the hash (CU-FIRST-IMAGE-8). Known by its hash in D50ssh, so its text is not here either.
fn is_public(root: &Root, password: &Secret) -> Result<bool, String> {
    let script = std::fs::read(root.path(D50SSH)).unwrap_or_default();
    let public = whole_lines(&script)
        .find_map(|line| line.strip_prefix(b"DEFAULT_HASH="))
        .and_then(|value| value.strip_prefix(b"'")?.strip_suffix(b"'"))
        .unwrap_or_default();
    let Some(salt) = salt_of(public) else {
        return Err("D50ssh names no public password to compare with; nothing changed".to_owned());
    };
    let hash = crypt(root, password, Some(salt))?;
    // With another salt the two would differ for every password, the public one too.
    if salt_of(&hash) != Some(salt) {
        return Err("cryptpw did not take the salt; nothing changed".into());
    }
    Ok(hash == public)
}

/// cryptpw's SHA-512 hash of the password, with a random salt when none is given.
fn crypt(root: &Root, password: &Secret, salt: Option<&str>) -> Result<Vec<u8>, String> {
    let run = || {
        let mut child = root
            .command("cryptpw")
            .args(["-m", "sha512"])
            .args(salt.map(|salt| ["-S", salt]).into_iter().flatten())
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()?;
        if let Some(mut pipe) = child.stdin.take() {
            // Its exit status says what became of it.
            let _ = pipe
                .write_all(&password.0)
                .and_then(|()| pipe.write_all(b"\n"));
        }
        child.wait_with_output()
    };
    let out = run()
        .ok()
        .filter(|out: &std::process::Output| out.status.success())
        .ok_or("cryptpw failed; nothing changed")?;
    let mut hash = out.stdout;
    while hash.last() == Some(&b'\n') {
        hash.pop();
    }
    if !hash.starts_with(b"$6$") {
        return Err("cryptpw gave no SHA-512 hash; nothing changed".into());
    }
    if salt_of(&hash).is_none() {
        return Err("cryptpw gave an unexpected hash; nothing changed".into());
    }
    Ok(hash)
}

fn hash_file(root: &Root) -> (PathBuf, PathBuf) {
    let folder = root.config("/ssh");
    let file = folder.join("root.hash");
    (folder, file)
}

/// Makes this the only thimsy-ssh-passwd at work in root's own `folder`, until the lock goes. Then what a power cut
/// left of an earlier one can go too.
fn lock(folder: &Path, file: &Path) -> Result<File, String> {
    if !is_own_folder(folder) {
        let folder = folder.display();
        return Err(format!(
            "{folder} is not root's own folder; nothing changed"
        ));
    }
    let lock = File::open(folder)
        .and_then(|folder| folder.lock().map(|()| folder))
        .map_err(|e| {
            format!(
                "could not lock {}: {}; nothing changed",
                folder.display(),
                why(&e)
            )
        })?;
    atomic_file::remove_stale_temps(file.as_os_str().as_bytes());
    // The name that the script before this program used.
    let _ = std::fs::remove_file(folder.join("root.hash.new"));
    Ok(lock)
}

fn store(root: &Root, hash: &[u8]) -> Result<File, String> {
    let (folder, file) = hash_file(root);
    if folder.is_symlink() || file.is_symlink() {
        return Err(format!(
            "{} or root.hash is a link; nothing changed",
            folder.display()
        ));
    }
    let made = match folder.parent() {
        Some(parent) => std::fs::create_dir_all(parent),
        None => Ok(()),
    };
    made.and_then(|()| match DirBuilder::new().mode(0o700).create(&folder) {
        Err(e) if e.kind() != io::ErrorKind::AlreadyExists => Err(e),
        _ => Ok(()),
    })
    .map_err(|e| format!("could not make {}: {}", folder.display(), why(&e)))?;
    let lock = lock(&folder, &file)?;
    lock.set_permissions(Permissions::from_mode(0o700))
        .map_err(|e| format!("could not close {}: {}", folder.display(), why(&e)))?;
    let options = WriteOptions {
        mode: 0o600,
        durable: true,
        keep_owner: false,
    };
    atomic_file::write(
        file.as_os_str().as_bytes(),
        &[hash, b"\n"].concat(),
        &options,
    )
    .map_err(|e| format!("{e}; nothing changed"))?;
    Ok(lock)
}

/// No password of the user's own.
fn forget(root: &Root) -> Result<&'static str, String> {
    let (folder, file) = hash_file(root);
    let mut held = None;
    if folder.symlink_metadata().is_ok() {
        let lock = held.insert(lock(&folder, &file)?);
        match std::fs::remove_file(&file) {
            Err(e) if e.kind() != io::ErrorKind::NotFound => {
                return Err(format!("could not remove {}: {}", file.display(), why(&e)));
            }
            _ => {}
        }
        let _ = lock.sync_all();
    }
    apply(root)?;
    Ok(if root.is_dev() {
        "SSH password: back to the default"
    } else {
        "SSH password removed: only a key logs in"
    })
}

/// SSH takes the hash that is stored now, if it runs.
fn apply(root: &Root) -> Result<(), String> {
    let d50 = root.path(D50SSH);
    if !is_executable(&d50) {
        return Ok(());
    }
    let taken = Command::new(d50)
        .arg("password")
        .stdin(Stdio::null())
        .status();
    if taken.is_ok_and(|status| status.success()) {
        return Ok(());
    }
    Err("the password is stored, but SSH did not take it; it will at its next start".into())
}
