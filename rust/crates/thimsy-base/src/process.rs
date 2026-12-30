// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Processes and signals as the image's small programs need them, which std::process does not give: a session of
//! one's own, a child that is stopped or lowered before it runs, the exit of any child, a blocked signal waited for.

use std::ffi::{CString, c_char, c_int, c_long, c_ulong, c_void};
use std::fs::OpenOptions;
use std::io::{self, Write};
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd, RawFd};
use std::os::unix::ffi::OsStringExt;
use std::os::unix::fs::{FileTypeExt, OpenOptionsExt};
use std::time::Duration;

use crate::sys::{self, EINTR, check, code, errno};

pub const SIGHUP: c_int = 1;
pub const SIGINT: c_int = 2;
pub const SIGKILL: c_int = 9;
pub const SIGPIPE: c_int = 13;
pub const SIGTERM: c_int = 15;
pub const SIGCHLD: c_int = 17;
pub const SIGCONT: c_int = 18;
pub const SIGSTOP: c_int = 19;

const SIG_DFL: usize = 0;
const SIG_IGN: usize = 1;
const SIG_ERR: usize = usize::MAX;
const SIG_BLOCK: c_int = 0;
const SIG_SETMASK: c_int = 2;

const WNOHANG: c_int = 1;
const WUNTRACED: c_int = 2;

const SCHED_OTHER: c_int = 0;
const SCHED_IDLE: c_int = 5;
#[cfg(target_arch = "aarch64")]
const SYS_IOPRIO_SET: c_long = 30;
#[cfg(target_arch = "x86_64")]
const SYS_IOPRIO_SET: c_long = 251;
const SYS_PIDFD_OPEN: c_long = 434;
const IOPRIO_WHO_PROCESS: c_long = 1;
/// linux/ioprio.h: IOPRIO_PRIO_VALUE(IOPRIO_CLASS_IDLE, 0)
const IOPRIO_IDLE: c_long = 3 << 13;

/// glibc's sigset_t: 1024 bits.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct SignalSet([c_ulong; 16]);

#[repr(C)]
struct Timespec {
    sec: i64,
    nsec: i64,
}

unsafe extern "C" {
    static mut environ: *const *const c_char;
    fn execvp(file: *const c_char, argv: *const *const c_char) -> c_int;
    fn fork() -> c_int;
    fn getpid() -> c_int;
    fn getsid(pid: c_int) -> c_int;
    fn kill(pid: c_int, signal: c_int) -> c_int;
    fn raise(signal: c_int) -> c_int;
    fn sched_setscheduler(pid: c_int, policy: c_int, param: *const c_int) -> c_int;
    fn setsid() -> c_int;
    fn signal(number: c_int, handler: usize) -> usize;
    fn signalfd(fd: c_int, set: *const SignalSet, flags: c_int) -> c_int;
    fn sigprocmask(how: c_int, set: *const SignalSet, old: *mut SignalSet) -> c_int;
    fn sigtimedwait(set: *const SignalSet, info: *mut c_void, timeout: *const Timespec) -> c_int;
    fn syscall(number: c_long, ...) -> c_long;
    fn waitpid(pid: c_int, status: *mut c_int, options: c_int) -> c_int;
}

impl SignalSet {
    pub fn new(signals: &[c_int]) -> Self {
        let mut set = [0; 16];
        for signal in signals {
            // Signals count from 1, bits from 0.
            let bit = (signal - 1) as usize;
            set[bit / 64] |= 1 << (bit % 64);
        }
        Self(set)
    }

    /// Blocks these signals beside those blocked already, and returns what was blocked before.
    pub fn block(&self) -> Self {
        let mut old = Self::new(&[]);
        // SAFETY: both are whole sigset_t's, which C reads and writes.
        unsafe { sigprocmask(SIG_BLOCK, self, &mut old) };
        old
    }

    /// Blocks these signals and no others.
    pub fn set(&self) {
        // SAFETY: a whole sigset_t to read; no old one is asked for.
        unsafe { sigprocmask(SIG_SETMASK, self, std::ptr::null_mut()) };
    }

    /// A non-blocking descriptor to read these signals from, which are blocked ([`read_signal`]).
    pub fn descriptor(&self) -> io::Result<OwnedFd> {
        // SAFETY: a sigset_t to read; -1 asks for a new descriptor.
        let fd = check(unsafe { signalfd(-1, self, sys::O_NONBLOCK | sys::O_CLOEXEC) })?;
        // SAFETY: a new descriptor that nothing else owns.
        Ok(unsafe { OwnedFd::from_raw_fd(fd) })
    }

    /// Waits for one of these signals, which are blocked, for `timeout` at most.
    pub fn wait(&self, timeout: Duration) {
        let timeout = Timespec {
            sec: timeout.as_secs() as i64,
            nsec: i64::from(timeout.subsec_nanos()),
        };
        // SAFETY: a sigset_t and a timespec to read; what the signal says is not asked for.
        unsafe { sigtimedwait(self, std::ptr::null_mut(), &timeout) };
    }
}

/// The next signal that waits at a [`SignalSet::descriptor`]; None when none does.
pub fn read_signal(fd: &OwnedFd) -> Option<c_int> {
    let mut about = [0; 128]; // struct signalfd_siginfo, the signal's number first
    match sys::read_some(fd.as_raw_fd(), &mut about) {
        Ok(n) if n == about.len() => {
            let number = u32::from_ne_bytes([about[0], about[1], about[2], about[3]]);
            c_int::try_from(number).ok()
        }
        _ => None,
    }
}

/// A descriptor that becomes readable when the process ends. An error from a kernel without them (before 5.3).
pub fn open_pidfd(pid: i32) -> io::Result<OwnedFd> {
    // SAFETY: two numbers.
    let fd = unsafe { syscall(SYS_PIDFD_OPEN, c_long::from(pid), c_long::from(0)) };
    let fd = check(fd as c_int)?; // the kernel closes it at an exec by itself
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

/// The system's own action for a signal again.
pub fn default_action(number: c_int) {
    // SAFETY: SIG_DFL is no function of this program's.
    unsafe { signal(number, SIG_DFL) };
}

pub fn ignore(number: c_int) {
    // SAFETY: SIG_IGN is no function of this program's.
    let old = unsafe { signal(number, SIG_IGN) };
    debug_assert_ne!(old, SIG_ERR);
}

/// kill: `pid` below 0 is a process group. The error is C's number.
pub fn send_signal(pid: i32, number: c_int) -> Result<(), i32> {
    // SAFETY: no memory is passed.
    match unsafe { kill(pid, number) } {
        0 => Ok(()),
        _ => Err(errno()),
    }
}

/// A signal to this thread itself.
pub fn raise_signal(number: c_int) {
    // SAFETY: no memory is passed.
    unsafe { raise(number) };
}

/// A session of its own. False: this stays in its parent's.
pub fn own_session() -> bool {
    // SAFETY: none of them touches memory.
    unsafe { setsid() != -1 || getsid(0) == getpid() }
}

/// SCHED_IDLE for one thread, or the usual policy; 0 is this one. A kernel that refuses leaves it as it was.
pub fn set_idle_policy(thread: i32, idle: bool) {
    let policy = if idle { SCHED_IDLE } else { SCHED_OTHER };
    // SAFETY: struct sched_param is one int, which these policies want 0.
    unsafe { sched_setscheduler(thread, policy, &0) };
}

/// The lowest priorities for the processor (SCHED_IDLE) and the card (the idle I/O class) for the process `pid`, or the
/// usual ones; 0 is this process. A kernel that refuses one leaves it as it was.
pub fn set_idle_priorities(pid: i32, idle: bool) {
    set_idle_policy(pid, idle);
    set_io_priority(pid, if idle { IOPRIO_IDLE } else { 0 });
}

/// ioprio_set: a process's class and level for the card, as the kernel numbers them; 0 is this process.
pub fn set_io_priority(pid: i32, value: c_long) {
    // SAFETY: three numbers.
    unsafe { syscall(SYS_IOPRIO_SET, IOPRIO_WHO_PROCESS, c_long::from(pid), value) };
}

/// How a child ended, or that it was stopped: waitpid's status.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Status {
    Exited(i32),
    Signaled(i32),
    Stopped,
}

impl Status {
    fn from_raw(raw: c_int) -> Self {
        match raw & 0x7f {
            0 => Self::Exited(raw >> 8 & 0xff),
            0x7f => Self::Stopped,
            signal => Self::Signaled(signal),
        }
    }

    /// As a shell has it: the exit code, or 128 and the signal's number.
    pub fn shell_code(self) -> i32 {
        match self {
            Self::Exited(code) => code,
            Self::Signaled(signal) => 128 + signal,
            Self::Stopped => 128 + SIGSTOP,
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Wait {
    /// Until the child has ended
    End,
    /// Until it has ended or was stopped
    EndOrStop,
    /// Not at all: None when it still runs
    Now,
}

/// waitpid, tried again after a signal. `pid` -1 is any child.
pub fn wait_child(pid: i32, how: Wait) -> io::Result<Option<(i32, Status)>> {
    let options = match how {
        Wait::End => 0,
        Wait::EndOrStop => WUNTRACED,
        Wait::Now => WNOHANG,
    };
    let mut status = 0;
    loop {
        // SAFETY: waitpid writes the one int.
        match check(unsafe { waitpid(pid, &mut status, options) }) {
            Ok(0) => return Ok(None),
            Ok(pid) => return Ok(Some((pid, Status::from_raw(status)))),
            Err(e) if code(&e) == EINTR => {}
            Err(e) => return Err(e),
        }
    }
}

/// 0 in the child, else the child's number.
///
/// # Safety
///
/// As C's: when other threads run, the child may only make calls that are safe in a signal handler until it runs
/// another program or ends with [`exit_now`]. It must not allocate: another thread may have held that lock.
pub unsafe fn fork_process() -> io::Result<i32> {
    // SAFETY: the caller's.
    check(unsafe { fork() })
}

/// Ends the process without anything that Rust or C does at a usual exit: a forked child that could not start its
/// program.
pub fn exit_now(status: i32) -> ! {
    unsafe extern "C" {
        fn _exit(status: c_int) -> !;
    }
    // SAFETY: it takes no memory and does not return.
    unsafe { _exit(status) }
}

/// A program's name, arguments and environment, laid out as exec wants them, before a fork.
pub struct Program {
    strings: Vec<CString>,
    argv: Vec<*const c_char>,
    env: Option<Vec<*const c_char>>,
}

impl Program {
    /// `argv[0]` is a path, or a name looked up in PATH. `env`, NAME=VALUE, is added to this process's environment, or
    /// replaces what it has of a name. None: a NUL in the text, or no `argv[0]`.
    pub fn new<S: AsRef<[u8]>>(argv: &[S], env: &[Vec<u8>]) -> Option<Self> {
        if argv.is_empty() {
            return None;
        }
        let mut strings = Vec::new();
        let mut add = |text: &[u8]| -> Option<*const c_char> {
            strings.push(CString::new(text).ok()?);
            // The string's bytes stay where they are when `strings` or this struct moves.
            strings.last().map(|s| s.as_ptr())
        };
        let mut arg_pointers = Vec::new();
        for arg in argv {
            arg_pointers.push(add(arg.as_ref())?);
        }
        arg_pointers.push(std::ptr::null());
        let mut env_pointers = None;
        if !env.is_empty() {
            let name = |entry: &[u8]| {
                entry
                    .iter()
                    .position(|c| *c == b'=')
                    .map(|at| entry[..at].to_vec())
            };
            let replaced: Vec<_> = env.iter().filter_map(|entry| name(entry)).collect();
            let mut pointers = Vec::new();
            for (key, value) in std::env::vars_os() {
                let key = key.into_vec();
                if !replaced.contains(&key) {
                    pointers.push(add(&[&key, &b"="[..], &value.into_vec()].concat())?);
                }
            }
            for entry in env {
                pointers.push(add(entry)?);
            }
            pointers.push(std::ptr::null());
            env_pointers = Some(pointers);
        }
        Some(Self {
            strings,
            argv: arg_pointers,
            env: env_pointers,
        })
    }

    /// Becomes the program; returns, with C's error number, only when that failed. Allocates nothing, so a forked child
    /// may call it.
    pub fn exec(&self) -> i32 {
        debug_assert!(!self.strings.is_empty());
        // SAFETY: argv and env are lists of pointers into `strings`, each with its null at the end, and exec copies
        // them. `environ` is written where no other thread reads it: in a forked child, or in a program with one
        // thread, whose environment this then is.
        unsafe {
            if let Some(env) = &self.env {
                environ = env.as_ptr();
            }
            execvp(self.argv[0], self.argv.as_ptr());
        }
        errno()
    }
}

/// A program started in a session of its own, so that a signal to its process group (-pid) reaches its helpers too.
pub struct Child<'a> {
    pub program: &'a Program,
    /// Its name in the message of an exec that failed
    pub name: &'a [u8],
    /// This program's, for the same message
    pub parent: &'a str,
    /// Takes stdout and stderr, appended. Nothing is followed or waited for there: a link or a FIFO is left alone, and
    /// the output goes to /dev/null, as it does when this is None.
    pub log: Option<&'a [u8]>,
    /// A descriptor it inherits, and the number it has there
    pub keep: Option<(RawFd, RawFd)>,
}

impl Child<'_> {
    /// Its pid. A program that cannot be run is no error here: the child says so in its log and exits with 127. Its
    /// signals are as at the system's start, whatever this process blocked or ignored.
    pub fn start(&self) -> io::Result<i32> {
        // SAFETY: the child makes system calls, opens files and at last formats one message. That may allocate, which
        // glibc allows after a fork, whatever the other threads did.
        match unsafe { fork_process() }? {
            0 => self.become_it(),
            pid => Ok(pid),
        }
    }

    fn become_it(&self) -> ! {
        // Above the standard ones and the number it gets first, so that nothing below closes it.
        let keep = self
            .keep
            .and_then(|(from, to)| Some((sys::copy_above(from, 64).ok()?, to)));
        SignalSet::new(&[]).set();
        for number in [SIGCHLD, SIGTERM, SIGINT, SIGHUP, SIGPIPE] {
            default_action(number);
        }
        own_session();
        let null = |write: bool| {
            OpenOptions::new()
                .read(!write)
                .write(write)
                .open("/dev/null")
        };
        let input = null(false);
        let output = self.log.and_then(open_log).or_else(|| null(true).ok());
        // SAFETY: the three standard descriptors, and one that this new process has not opened.
        unsafe {
            if let Ok(input) = &input {
                let _ = sys::copy_to(input.as_raw_fd(), 0);
            }
            if let Some(output) = &output {
                let _ = sys::copy_to(output.as_raw_fd(), 1);
                let _ = sys::copy_to(output.as_raw_fd(), 2);
            }
            // Each is closed now, unless it is one of the three itself.
            for file in input.into_iter().chain(output) {
                if file.as_raw_fd() <= 2 {
                    std::mem::forget(file);
                }
            }
            if let Some((from, to)) = &keep {
                let _ = sys::copy_to(from.as_raw_fd(), *to);
            }
        }
        let error = sys::strerror(self.program.exec());
        let message = [
            self.parent.as_bytes(),
            b": exec ",
            self.name,
            b": ",
            error.as_bytes(),
            b"\n",
        ];
        let _ = io::stderr().write_all(&message.concat());
        exit_now(127)
    }
}

/// A program's log, to append to. In a folder of Nano's user a link or a FIFO can be planted under its name: only a
/// regular file or a device such as /dev/null is opened, and nothing is waited for.
pub fn open_log(path: &[u8]) -> Option<std::fs::File> {
    let file = OpenOptions::new()
        .append(true)
        .create(true)
        .mode(0o644)
        .custom_flags(sys::O_NOFOLLOW | sys::O_NONBLOCK)
        .open(crate::path(path))
        .ok()?;
    let kind = file.metadata().ok()?.file_type();
    if !kind.is_file() && !kind.is_char_device() {
        return None;
    }
    let _ = sys::set_nonblocking(file.as_raw_fd(), false);
    Some(file)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_status_is_read_as_c_reads_it() {
        assert_eq!(Status::from_raw(3 << 8), Status::Exited(3));
        assert_eq!(Status::from_raw(9), Status::Signaled(9));
        assert_eq!(Status::from_raw(11 | 0x80), Status::Signaled(11)); // with a core file
        assert_eq!(Status::from_raw(19 << 8 | 0x7f), Status::Stopped);
        assert_eq!(Status::Signaled(15).shell_code(), 143);
    }

    #[test]
    fn a_program_needs_a_name_and_no_nul() {
        assert!(Program::new::<&str>(&[], &[]).is_none());
        assert!(Program::new(&["a\0b"], &[]).is_none());
        assert!(Program::new(&["a"], &[b"X=1".to_vec()]).is_some());
    }
}
