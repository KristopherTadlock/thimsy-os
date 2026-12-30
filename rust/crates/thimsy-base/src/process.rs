// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Processes and signals as the image's small programs need them, which std::process does not give: a session of
//! one's own, a child that is stopped or lowered before it runs, the exit of any child, a blocked signal waited for.

use std::ffi::{CString, c_char, c_int, c_long, c_ulong, c_void};
use std::io;
use std::os::unix::ffi::OsStringExt;
use std::time::Duration;

use crate::sys::{EINTR, check, code, errno};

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

/// The lowest priorities for the processor (SCHED_IDLE) and the card (the idle I/O class) for the process `pid`, or the
/// usual ones; 0 is this process. A kernel that refuses one leaves it as it was.
pub fn set_idle_priorities(pid: i32, idle: bool) {
    let (policy, io) = if idle {
        (SCHED_IDLE, IOPRIO_IDLE)
    } else {
        (SCHED_OTHER, 0)
    };
    // SAFETY: struct sched_param is one int, which these policies want 0. ioprio_set takes three numbers.
    unsafe {
        sched_setscheduler(pid, policy, &0);
        syscall(SYS_IOPRIO_SET, IOPRIO_WHO_PROCESS, c_long::from(pid), io);
    }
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
