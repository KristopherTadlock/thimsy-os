// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What a process is and may do: its session, its priorities, its descriptors, its memory, the end of its children, and
//! the rights it gives up.

use std::ffi::{c_int, c_long, c_uint, c_ulong};
use std::io;
use std::os::fd::{AsRawFd, BorrowedFd, OwnedFd, RawFd};
use std::rc::Rc;

use thimsy_base::process::set_io_priority;
use thimsy_base::sys::{check, copy_above, copy_to};

unsafe extern "C" {
    // In glibc, but in no header of its own.
    fn capset(header: *mut [u32; 2], data: *const [[u32; 3]; 2]) -> c_int;
    fn close(fd: c_int) -> c_int;
    fn getpgid(pid: c_int) -> c_int;
    fn getresgid(real: *mut u32, effective: *mut u32, saved: *mut u32) -> c_int;
    fn getresuid(real: *mut u32, effective: *mut u32, saved: *mut u32) -> c_int;
    fn getsid(pid: c_int) -> c_int;
    fn mlockall(flags: c_int) -> c_int;
    fn munlockall() -> c_int;
    fn nice(more: c_int) -> c_int;
    fn prctl(option: c_int, ...) -> c_int;
    fn setgroups(count: usize, groups: *const u32) -> c_int;
    fn setresgid(real: u32, effective: u32, saved: u32) -> c_int;
    fn setresuid(real: u32, effective: u32, saved: u32) -> c_int;
    fn setrlimit(resource: c_int, limit: *const [u64; 2]) -> c_int;
    fn waitid(kind: c_int, id: c_uint, info: *mut ChildInfo, options: c_int) -> c_int;
}

/// The session a process is in; -1 when there is no such process.
pub fn session_of(pid: i32) -> i32 {
    // SAFETY: a number.
    unsafe { getsid(pid) }
}

/// The process group a process is in, 0 for this one; -1 when there is no such process.
pub fn group_of(pid: i32) -> i32 {
    // SAFETY: a number.
    unsafe { getpgid(pid) }
}

/// Adds to this process's nice value.
pub fn add_nice(more: i32) {
    // SAFETY: a number.
    unsafe { nice(more) };
}

/// This process's I/O in the best-effort class, at its lowest level (gammaos-nano.rc's ioprio be 7).
pub fn lowest_io_priority() {
    const IOPRIO_CLASS_BE: c_long = 2;
    set_io_priority(0, IOPRIO_CLASS_BE << 13 | 7);
}

// ---- Descriptors ----------------------------------------------------------------------------------------------------

/// Closes every descriptor from 3 on.
///
/// # Safety
///
/// A forked child that ends without a drop of anything that owns one.
pub unsafe fn close_all_above_standard() {
    for fd in 3..1024 {
        // SAFETY: the caller's.
        unsafe { close(fd) };
    }
}

/// Makes an open file this process's standard input too, kept at an exec. For a child between its fork and its exec.
pub fn as_standard_input(file: BorrowedFd<'_>) -> io::Result<()> {
    as_standard(file, 0)
}

/// The same for standard input, output or error (0, 1, 2); an error for another number.
pub fn as_standard(file: BorrowedFd<'_>, number: RawFd) -> io::Result<()> {
    if !(0..=2).contains(&number) {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    // SAFETY: the standard descriptors belong to nothing in this program; the numbers are always taken.
    unsafe { copy_to(file.as_raw_fd(), number) }
}

/// In a child before its exec: each file gets the number beside it, below 10, and is kept at the exec. Each is copied
/// to a free number first, so one that is another's target is not overwritten; the copies are closed again.
///
/// # Safety
///
/// Only in such a child: what owned one of the numbers before owns another file then.
pub unsafe fn place_files(files: &[(Rc<OwnedFd>, RawFd)]) -> io::Result<()> {
    let copies = files
        .iter()
        .map(|(file, _)| copy_above(file.as_raw_fd(), 10));
    let copies = copies.collect::<io::Result<Vec<_>>>()?;
    for (copy, (_, to)) in copies.iter().zip(files) {
        // SAFETY: the caller's.
        unsafe { copy_to(copy.as_raw_fd(), *to) }?;
    }
    Ok(())
}

// ---- Memory ---------------------------------------------------------------------------------------------------------

const MCL_CURRENT: c_int = 1;
const MCL_FUTURE: c_int = 2;
const MCL_ONFAULT: c_int = 4;

/// What this program uses stays in memory from then on; nothing is read in for it. Nothing changes where the kernel
/// refuses it.
pub fn lock_memory_as_used() {
    // SAFETY: a number.
    unsafe { mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT) };
}

/// Reads in all of this program and keeps it in memory.
pub fn lock_all_memory() -> io::Result<()> {
    // SAFETY: a number.
    check(unsafe { mlockall(MCL_CURRENT) }).map(drop)
}

pub fn unlock_memory() {
    // SAFETY: no memory is passed.
    unsafe { munlockall() };
}

// ---- Children that have ended ---------------------------------------------------------------------------------------

const P_ALL: c_int = 0;
const P_PID: c_int = 1;
const WNOHANG: c_int = 1;
const WEXITED: c_int = 4;
const WNOWAIT: c_int = 0x0100_0000;
const CLD_DUMPED: c_int = 3;

/// siginfo_t, as waitid fills it. rust/abi.sh has the places of what is read of it.
#[repr(C)]
#[derive(Default)]
struct ChildInfo {
    si_signo: c_int,
    si_errno: c_int,
    si_code: c_int,
    space: c_int,
    si_pid: c_int,
    rest: [c_int; 27],
}
const _: () = assert!(size_of::<ChildInfo>() == 128);

/// A child that has ended and is still to be collected.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct EndedChild {
    pub pid: i32,
    /// The kernel wrote its memory to a file (WCOREDUMP).
    pub wrote_core: bool,
}

/// The child with this pid, or any, once it has ended. An error when there is no such child.
fn look_for_end(pid: Option<i32>) -> io::Result<Option<EndedChild>> {
    let (kind, id) = pid.map_or((P_ALL, 0), |pid| (P_PID, pid.cast_unsigned()));
    let mut info = ChildInfo::default();
    // SAFETY: the C library writes one siginfo_t.
    check(unsafe { waitid(kind, id, &mut info, WEXITED | WNOHANG | WNOWAIT) })?;
    Ok((info.si_pid > 0).then_some(EndedChild {
        pid: info.si_pid,
        wrote_core: info.si_code == CLD_DUMPED,
    }))
}

/// Any child that has ended.
pub fn ended_child() -> Option<EndedChild> {
    look_for_end(None).ok().flatten()
}

/// Whether a child has ended and only waits to be reaped, which this does not do.
pub fn has_ended(pid: i32) -> bool {
    pid > 0 && matches!(look_for_end(Some(pid)), Ok(Some(_)))
}

/// Whether this child has ended, or is none (any more).
pub fn no_longer_runs(pid: i32) -> bool {
    look_for_end(Some(pid)).map_or(true, |ended| ended.is_some())
}

// ---- Rights ---------------------------------------------------------------------------------------------------------

pub const RLIMIT_CORE: c_int = 4;
pub const RLIMIT_MEMLOCK: c_int = 8;
pub const RLIMIT_NICE: c_int = 13;
pub const RLIMIT_RTPRIO: c_int = 14;

const PR_CAPBSET_DROP: c_int = 24;
const PR_SET_SECUREBITS: c_int = 28;
const PR_SET_NO_NEW_PRIVS: c_int = 38;
const PR_CAP_AMBIENT: c_int = 47;
const PR_CAP_AMBIENT_CLEAR_ALL: c_ulong = 4;
const SECBIT_NOROOT: c_ulong = 1;
const SECBIT_NOROOT_LOCKED: c_ulong = 2;
const SECBIT_NO_SETUID_FIXUP: c_ulong = 4;
const SECBIT_NO_SETUID_FIXUP_LOCKED: c_ulong = 8;
const SECBIT_KEEP_CAPS_LOCKED: c_ulong = 32;
pub const CAP_MKNOD: u32 = 27;

/// Sets an RLIMIT_, soft and hard alike.
pub fn set_limit(resource: c_int, value: u64) -> io::Result<()> {
    // SAFETY: a struct rlimit is two 64-bit numbers here, which the call reads.
    check(unsafe { setrlimit(resource, &[value, value]) }).map(drop)
}

pub fn set_groups(groups: &[u32]) -> io::Result<()> {
    // SAFETY: as many numbers as the count says.
    check(unsafe { setgroups(groups.len(), groups.as_ptr()) }).map(drop)
}

/// The real, effective and saved group.
pub fn set_group(gid: u32) -> io::Result<()> {
    // SAFETY: numbers.
    check(unsafe { setresgid(gid, gid, gid) }).map(drop)
}

/// The real, effective and saved user.
pub fn set_user(uid: u32) -> io::Result<()> {
    // SAFETY: numbers.
    check(unsafe { setresuid(uid, uid, uid) }).map(drop)
}

/// This process's real, effective and saved users, and its groups the same way.
pub fn all_ids() -> io::Result<([u32; 3], [u32; 3])> {
    let ([mut r, mut e, mut s], [mut rg, mut eg, mut sg]) = ([0; 3], [0; 3]);
    // SAFETY: three numbers, which the call writes.
    check(unsafe { getresuid(&mut r, &mut e, &mut s) })?;
    // SAFETY: as above.
    check(unsafe { getresgid(&mut rg, &mut eg, &mut sg) })?;
    Ok(([r, e, s], [rg, eg, sg]))
}

const NONE: c_ulong = 0;

/// An exec, of a set-uid program too, gives this process and what it starts no more rights than it has.
pub fn no_new_privileges() -> io::Result<()> {
    // SAFETY: numbers.
    check(unsafe { prctl(PR_SET_NO_NEW_PRIVS, 1 as c_ulong, NONE, NONE, NONE) }).map(drop)
}

/// Root that execs a program gains no capability by it, locked.
pub fn no_capabilities_for_root() -> io::Result<()> {
    let bits = SECBIT_NOROOT
        | SECBIT_NOROOT_LOCKED
        | SECBIT_NO_SETUID_FIXUP
        | SECBIT_NO_SETUID_FIXUP_LOCKED
        | SECBIT_KEEP_CAPS_LOCKED;
    // SAFETY: numbers.
    check(unsafe { prctl(PR_SET_SECUREBITS, bits, NONE, NONE, NONE) }).map(drop)
}

/// Drops a capability from the bounding set: no exec gives it back.
pub fn drop_capability(capability: u32) -> io::Result<()> {
    let capability = c_ulong::from(capability);
    // SAFETY: numbers.
    check(unsafe { prctl(PR_CAPBSET_DROP, capability, NONE, NONE, NONE) }).map(drop)
}

/// Gives up every capability that this process has, the ambient ones included.
pub fn clear_capabilities() -> io::Result<()> {
    const VERSION_3: u32 = 0x2008_0522;
    let mut header = [VERSION_3, 0];
    // SAFETY: the header, and the two structs of three numbers each that this version of it has.
    check(unsafe { capset(&mut header, &[[0; 3]; 2]) })?;
    // SAFETY: numbers.
    unsafe { prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, NONE, NONE, NONE) };
    Ok(())
}
