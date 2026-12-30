// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Processes: start (fork and exec, with a hook run in the child before exec), wait, signal, and what /proc and a
//! child's log tell of them.

use std::ffi::c_int;
use std::fs::{File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::mem::ManuallyDrop;
use std::os::fd::{AsRawFd, OwnedFd, RawFd};
use std::os::unix::fs::{FileTypeExt, OpenOptionsExt};
use std::rc::Rc;
use std::time::{Duration, Instant};

use thimsy_base::process::{self, SIGKILL, SignalSet, Status, Wait};
use thimsy_base::session_weight::set_session_nice as write_session_nice;
use thimsy_base::sys::{self as base, EPERM};
use thimsy_base::{atomic_file, show};

use super::sys;
use super::sysfs::text;

/// Runs in the child before exec, once its descriptors, session and priorities are set. An error, for its log, makes
/// the child exit with 126 without an exec. The session has one thread, so the hook may allocate.
pub type PreExec = Rc<dyn Fn() -> Result<(), String>>;

/// Starts a child whose end the module that gives this hears of; None when it could not start.
pub type Start<'a> = &'a dyn Fn(SpawnSpec) -> Option<i32>;

#[derive(Clone)]
pub struct SpawnSpec {
    /// `argv[0]` is the program: a path, or a name looked up in PATH.
    pub argv: Vec<Vec<u8>>,
    /// Extra NAME=VALUE entries
    pub env: Vec<Vec<u8>>,
    /// stdout and stderr are appended here; empty: /dev/null
    pub log_file: Vec<u8>,
    /// `log_file` is opened without being made: one that is not there gives /dev/null. For a log in a folder of another
    /// user's (Nano's log/nano), which the caller has just made as that user's (io/run_paths.rs give_file_in): the
    /// child opens it as root before `pre_exec` drops its rights, and root must never make a file of its own there (a
    /// name removed between the two stays gone).
    pub log_must_exist: bool,
    /// setsid(): its own process group (pgid == pid)
    pub new_session: bool,
    /// For a `new_session` this is also the session's own nice value, unless `session_nice` names another: the kernel
    /// shares a core between sessions first, so nice alone gives way to nothing outside its own
    /// (thimsy_base::session_weight; CU-KERNEL-CLEAN-3). A program that makes a session of its own later has the usual
    /// share there. Written while the child still is root, before `pre_exec`.
    pub nice: i32,
    pub session_nice: i32,
    /// Before /proc, for the session's nice value (the tests')
    pub proc_root: Vec<u8>,
    /// Written when it is not 0
    pub oom_score_adj: i32,
    /// The best-effort class at its lowest level (gammaos-nano.rc's ioprio be 7)
    pub ioprio_idle: bool,
    pub pre_exec: Option<PreExec>,
    /// Open files that the program gets, each as this number (3 to 9), placed after `pre_exec`
    pub files: Vec<(Rc<OwnedFd>, RawFd)>,
}

impl Default for SpawnSpec {
    fn default() -> Self {
        Self {
            argv: Vec::new(),
            env: Vec::new(),
            log_file: Vec::new(),
            log_must_exist: false,
            new_session: true,
            nice: 0,
            session_nice: 0,
            proc_root: Vec::new(),
            oom_score_adj: 0,
            ioprio_idle: false,
            pre_exec: None,
            files: Vec::new(),
        }
    }
}

impl SpawnSpec {
    pub fn new<S: Into<Vec<u8>>>(argv: impl IntoIterator<Item = S>) -> Self {
        Self {
            argv: argv.into_iter().map(Into::into).collect(),
            ..Self::default()
        }
    }

    /// A child of the session's own code, which never execs: `work` does all of it, without the session's descriptors,
    /// and its number is the exit code. `argv` is for messages.
    pub fn of_work<S: Into<Vec<u8>>>(
        argv: impl IntoIterator<Item = S>,
        work: impl Fn() -> i32 + 'static,
    ) -> Self {
        let child = move || {
            // SAFETY: the hook runs in the child alone, which ends right here.
            unsafe { close_inherited() };
            process::exit_now(work())
        };
        Self {
            pre_exec: Some(Rc::new(child)),
            ..Self::new(argv)
        }
    }

    /// The program's name, for a message.
    fn name(&self) -> String {
        self.argv
            .first()
            .map_or_else(String::new, |a| show(a).into_owned())
    }
}

/// The child's log, appended: never through a link (Nano's logs live in nano's own folder, where a link can be
/// planted), and never waiting on a FIFO planted there either (O_NONBLOCK, then only a regular file or a device like
/// /dev/null is kept, with the flag cleared again).
fn open_log(path: &[u8], create: bool) -> Option<File> {
    let file = OpenOptions::new()
        .append(true)
        .create(create)
        .mode(0o644)
        .custom_flags(base::O_NOFOLLOW | base::O_NONBLOCK)
        .open(thimsy_base::path(path))
        .ok()?;
    let kind = file.metadata().ok()?.file_type();
    if !kind.is_file() && !kind.is_char_device() {
        return None;
    }
    let _ = base::set_nonblocking(file.as_raw_fd(), false);
    Some(file)
}

/// For a [`PreExec`]: what the child writes to stderr goes to this file from here on.
pub fn stderr_to(file: &File) -> io::Result<()> {
    // SAFETY: nobody owns the number 2, and what is open there stays valid through the change.
    unsafe { base::copy_to(file.as_raw_fd(), 2) }
}

/// The same for its stdout.
pub fn stdout_to(file: &impl AsRawFd) -> io::Result<()> {
    // SAFETY: as above.
    unsafe { base::copy_to(file.as_raw_fd(), 1) }
}

fn dev_null(write: bool) -> Option<File> {
    let mut options = OpenOptions::new();
    options.read(!write).write(write);
    options.open("/dev/null").ok()
}

/// Starts the program and returns its pid. An exec that fails shows as the child exiting with 127, with the reason in
/// the log file.
pub fn spawn(spec: &SpawnSpec) -> io::Result<i32> {
    // Everything the child needs is built before the fork.
    let program = process::Program::new(&spec.argv, &spec.env)
        .ok_or_else(|| io::Error::other("nothing to run"))?;
    // SAFETY: the session has one thread, so the child may allocate; it ends in an exec or in exit_now.
    match unsafe { process::fork_process() }? {
        0 => become_it(spec, &program),
        pid => Ok(pid),
    }
}

/// In a child: the session blocks the signals it reads through signalfd; undo that.
pub fn usual_signals() {
    SignalSet::new(&[]).set();
    for number in [
        process::SIGCHLD,
        process::SIGTERM,
        process::SIGINT,
        process::SIGHUP,
        process::SIGPIPE,
    ] {
        process::default_action(number);
    }
}

fn become_it(spec: &SpawnSpec, program: &process::Program) -> ! {
    usual_signals();
    // Only for a session of its own: the parent's is the session program's, whose share stays.
    let session_nice = match spec.session_nice {
        0 => spec.nice,
        nice => nice,
    };
    if spec.new_session && process::own_session() && session_nice != 0 {
        write_session_nice(&spec.proc_root, "self", session_nice);
    }
    // Opened to be closed at the exec, so the originals never reach the program (the copies on 0 to 2 do).
    let input = dev_null(false);
    let log = Some(&spec.log_file).filter(|path| !path.is_empty());
    let output = log
        .and_then(|path| open_log(path, !spec.log_must_exist))
        .or_else(|| dev_null(true));
    // Not dropped: one of them may be 0, 1 or 2 itself, where the session was started without those.
    let (input, output) = (ManuallyDrop::new(input), ManuallyDrop::new(output));
    let copy = |from: &Option<File>, to: RawFd| {
        if let Some(from) = from {
            // SAFETY: a forked child, which ends in an exec or in exit_now.
            let _ = unsafe { base::copy_to(from.as_raw_fd(), to) };
        }
    };
    copy(&input, 0);
    copy(&output, 1);
    copy(&output, 2);
    if spec.nice != 0 {
        sys::add_nice(spec.nice);
    }
    if spec.oom_score_adj != 0
        && let Ok(mut file) = OpenOptions::new()
            .write(true)
            .open("/proc/self/oom_score_adj")
    {
        let _ = file.write(spec.oom_score_adj.to_string().as_bytes());
    }
    if spec.ioprio_idle {
        sys::lowest_io_priority();
    }
    let say = |message: String| {
        let _ = io::stderr().write_all(message.as_bytes());
    };
    let ready = spec.pre_exec.as_ref().map_or(Ok(()), |hook| hook());
    let placed = ready.and_then(|()| {
        // SAFETY: a forked child, which ends in an exec or in exit_now.
        let placed = unsafe { sys::place_files(&spec.files) };
        placed.map_err(|e| format!("dup2: {}", base::strerror(base::code(&e))))
    });
    if let Err(why) = placed {
        say(format!(
            "thimsy-session: not starting {}: {why}\n",
            spec.name()
        ));
        process::exit_now(126);
    }
    let why = base::strerror(program.exec());
    say(format!("thimsy-session: exec {}: {why}\n", spec.name()));
    process::exit_now(127)
}

/// The nice value of the session that a spawned process leads, against the other sessions ([`SpawnSpec::nice`]); 0 is
/// the usual share. False when it leads none (yet), or this kernel has no such value.
pub fn set_session_nice(pid: i32, nice: i32, proc_root: &[u8]) -> bool {
    // A child that has not come to its setsid yet is still in this program's own session.
    pid > 0 && sys::session_of(pid) == pid && write_session_nice(proc_root, &pid.to_string(), nice)
}

/// For a child that never execs (a [`PreExec`] that does the work and ends with exit_now): closes the session's
/// descriptors, which O_CLOEXEC does not do there. 0 to 2 stay.
///
/// # Safety
///
/// Only in such a child.
pub unsafe fn close_inherited() {
    // SAFETY: the caller's.
    unsafe { sys::close_all_above_standard() };
}

/// Forks a child of the session's own code, which does `work` and ends: with 0 when that is true, else with 1. For what
/// may take long or never end (a card that does not answer): the session waits for it only as long as it likes. The
/// child holds none of the session's descriptors.
pub fn in_child(work: impl FnOnce() -> bool) -> io::Result<i32> {
    // SAFETY: the session has one thread, so the child may allocate; it ends in exit_now.
    match unsafe { process::fork_process() }? {
        0 => {
            // SAFETY: such a child.
            unsafe { close_inherited() };
            process::exit_now(if work() { 0 } else { 1 })
        }
        pid => Ok(pid),
    }
}

/// How a child ended as one number: the exit code, or -1 for a death by signal.
pub fn exit_code(status: Status) -> i32 {
    match status {
        Status::Exited(code) => code,
        Status::Signaled(_) | Status::Stopped => -1,
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Waited {
    Ended(Status),
    /// It is no child of this process, or no longer.
    NoChild,
    /// It has not ended by then: it is still a child, and the session's reap collects it later.
    TimedOut,
}

/// Waits up to `timeout_ms` for a child; below 0 for ever.
pub fn wait_child(pid: i32, timeout_ms: i64) -> Waited {
    let start = Instant::now();
    loop {
        match process::wait_child(pid, Wait::Now) {
            Ok(Some((_, status))) => return Waited::Ended(status),
            Ok(None) => {}
            Err(_) => return Waited::NoChild,
        }
        if timeout_ms >= 0 && start.elapsed().as_millis() as i64 > timeout_ms {
            return Waited::TimedOut;
        }
        std::thread::sleep(Duration::from_millis(5));
    }
}

/// How long [`run_wait`] waits for a child to go after its SIGKILL. One stuck in the kernel (a driver that did not wake
/// up, a dead card) takes the signal only when its call returns, which may be never.
pub const KILL_WAIT_MS: i64 = 1000;

/// Starts and waits up to `timeout_ms` (then SIGKILL to its group, and [`KILL_WAIT_MS`] at most for its end: this never
/// blocks for ever). The exit code, 128 and the signal's number for a signal death or a timeout, or -1 if it could not
/// be started; and why, when there is something to say.
pub fn run_wait(spec: &SpawnSpec, timeout_ms: i64) -> (i32, Option<String>) {
    let pid = match spawn(spec) {
        Ok(pid) => pid,
        Err(e) => return (-1, Some(spawn_error(&e))),
    };
    match wait_child(pid, timeout_ms) {
        Waited::Ended(status) => return (status.shell_code(), None),
        Waited::NoChild => return (-1, None),
        Waited::TimedOut => {}
    }
    // The group is there only once the child has called setsid().
    if !spec.new_session || process::send_signal(-pid, SIGKILL).is_err() {
        let _ = process::send_signal(pid, SIGKILL);
    }
    let why = match wait_child(pid, KILL_WAIT_MS) {
        Waited::TimedOut => "timed out, and it does not end",
        _ => "timed out",
    };
    (128 + SIGKILL, Some(why.into()))
}

/// A failed [`spawn`], for the log.
pub fn spawn_error(e: &io::Error) -> String {
    match e.raw_os_error() {
        Some(code) => format!("fork: {}", base::strerror(code)),
        None => e.to_string(),
    }
}

pub fn alive(pid: i32) -> bool {
    pid > 0 && matches!(process::send_signal(pid, 0 as c_int), Ok(()) | Err(EPERM))
}

/// A log that is a regular file, for reading: no link is followed and no FIFO waited on, as it may be in nano's own
/// folder.
fn log_to_read(path: &[u8]) -> Option<(File, u64)> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(base::O_NOFOLLOW | base::O_NONBLOCK)
        .open(thimsy_base::path(path))
        .ok()?;
    let about = file.metadata().ok().filter(|m| m.is_file())?;
    Some((file, about.len()))
}

fn read_from(mut file: File, from: u64, most: u64) -> Vec<u8> {
    let mut out = Vec::new();
    if file.seek(SeekFrom::Start(from)).is_ok() {
        let _ = file.take(most).read_to_end(&mut out);
    }
    out
}

/// The last line with text in it of a log that a child wrote (its end is read, 4 KiB at most), cut to 300 characters
/// and without control characters; empty when there is none.
pub fn last_log_line(path: &[u8]) -> Vec<u8> {
    const END: u64 = 4096;
    let Some((file, size)) = log_to_read(path) else {
        return Vec::new();
    };
    let read = read_from(file, size.saturating_sub(END), END);
    let blank = |c: &u8| matches!(c, b' ' | b'\t' | b'\r' | b'\n');
    let Some(end) = read.iter().rposition(|c| !blank(c)) else {
        return Vec::new();
    };
    let line = read[..=end].rsplit(|c| *c == b'\n').next();
    let line = line.unwrap_or_default().iter().take(300);
    line.map(|c| if *c < 0x20 || *c == 0x7f { b' ' } else { *c })
        .collect()
}

/// A log's length now, 0 without one.
pub fn log_size(path: &[u8]) -> u64 {
    std::fs::symlink_metadata(thimsy_base::path(path))
        .ok()
        .filter(|m| m.is_file())
        .map_or(0, |m| m.len())
}

/// What was written to a log since it had the length `from`, the last `most` bytes of it at most (all of it when the
/// log is shorter now: it was started anew).
pub fn log_since(path: &[u8], from: u64, most: u64) -> Vec<u8> {
    let Some((file, size)) = log_to_read(path) else {
        return Vec::new();
    };
    let from = if from > size { 0 } else { from };
    let from = from.max(size.saturating_sub(most));
    read_from(file, from, size - from)
}

/// A pid read from a file ("123\n"); 0 when missing or malformed, a number that no pid can be too.
pub fn read_pid_file(path: &[u8]) -> i32 {
    let text = atomic_file::read(path).unwrap_or_default();
    let mut value: i64 = 0;
    for c in text.iter().take_while(|c| c.is_ascii_digit()) {
        if value >= 1_000_000_000 {
            break;
        }
        value = value * 10 + i64::from(c - b'0');
    }
    i32::try_from(value).unwrap_or(0)
}

fn proc_file(root: &[u8], pid: i32, name: &str) -> Option<Vec<u8>> {
    let path = text([root, format!("/proc/{pid}/{name}").as_bytes()]);
    atomic_file::read(&path).ok()
}

/// /proc/<pid>/cmdline with NULs as spaces; empty if gone.
pub fn cmdline(pid: i32, proc_root: &[u8]) -> Vec<u8> {
    let mut line = proc_file(proc_root, pid, "cmdline").unwrap_or_default();
    for c in &mut line {
        if *c == 0 {
            *c = b' ';
        }
    }
    let end = line.iter().rposition(|c| *c != b' ');
    line.truncate(end.map_or(0, |last| last + 1));
    line
}

/// The real uid of a process, from /proc/<pid>/status's Uid: line; None if gone or unreadable.
pub fn process_uid(pid: i32, proc_root: &[u8]) -> Option<u32> {
    if pid <= 0 {
        return None;
    }
    let status = proc_file(proc_root, pid, "status")?;
    let line = status
        .split(|c| *c == b'\n')
        .skip(1)
        .find_map(|line| line.strip_prefix(b"Uid:"))?;
    let digits = line
        .iter()
        .skip_while(|c| matches!(c, b' ' | b'\t'))
        .take_while(|c| c.is_ascii_digit());
    let digits: Vec<u8> = digits.copied().collect();
    std::str::from_utf8(&digits).ok()?.parse().ok()
}
