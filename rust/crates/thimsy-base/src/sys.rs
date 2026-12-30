// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The C library's calls that Rust's standard library does not have, each behind a function that is safe to
//! call. Declared here and not taken from the `libc` crate: rust/ has no outside crates (rust/README.md), and
//! these are few. For 64-bit Linux only, the image's and the tests'.

use std::ffi::{CStr, CString, c_char, c_int, c_long, c_uint, c_ulong, c_void};
use std::fs::File;
use std::io;
use std::os::fd::{AsRawFd, FromRawFd, IntoRawFd, OwnedFd, RawFd};

#[cfg(not(all(target_os = "linux", target_pointer_width = "64", target_env = "gnu")))]
compile_error!("thimsy-base: its C declarations are for 64-bit Linux with glibc");

pub const EPERM: i32 = 1;
pub const ENOENT: i32 = 2;
pub const EINTR: i32 = 4;
pub const EIO: i32 = 5;
pub const ESRCH: i32 = 3;
pub const EBADF: i32 = 9;
pub const EAGAIN: i32 = 11;
pub const ENOMEM: i32 = 12;
pub const EACCES: i32 = 13;
pub const EBUSY: i32 = 16;
pub const EEXIST: i32 = 17;
pub const ENOTDIR: i32 = 20;
pub const EISDIR: i32 = 21;
pub const EINVAL: i32 = 22;
pub const EFBIG: i32 = 27;
pub const ENOSPC: i32 = 28;
pub const EROFS: i32 = 30;
pub const ENAMETOOLONG: i32 = 36;
pub const ENOTEMPTY: i32 = 39;
pub const ELOOP: i32 = 40;
pub const ENOBUFS: i32 = 105;
pub const ETIMEDOUT: i32 = 110;
pub const ECONNREFUSED: i32 = 111;
pub const EHOSTUNREACH: i32 = 113;
pub const EUCLEAN: i32 = 117;

pub const O_RDONLY: c_int = 0;
pub const O_NOCTTY: c_int = 0o400;
pub const O_NONBLOCK: c_int = 0o4000;
pub const O_CLOEXEC: c_int = 0o2000000;
/// The two that differ between the PC and the devices (asm/fcntl.h).
#[cfg(target_arch = "aarch64")]
pub const O_NOFOLLOW: c_int = 0o100000;
#[cfg(target_arch = "aarch64")]
pub const O_DIRECTORY: c_int = 0o40000;
#[cfg(target_arch = "x86_64")]
pub const O_NOFOLLOW: c_int = 0o400000;
#[cfg(target_arch = "x86_64")]
pub const O_DIRECTORY: c_int = 0o200000;

/// Names a file without opening it: for what kind of file it is.
pub const O_PATH: c_int = 0o10000000;
/// openat's folder for a path that is not in one.
pub const AT_FDCWD: RawFd = -100;

pub const POLLIN: i16 = 1;
pub const POLLOUT: i16 = 4;
pub const POLLERR: i16 = 8;
pub const POLLHUP: i16 = 0x10;
pub const POLLNVAL: i16 = 0x20;

pub const SIGPIPE: c_int = 13;

const EFD_CLOEXEC: c_int = O_CLOEXEC;
const EFD_NONBLOCK: c_int = O_NONBLOCK;

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct PollFd {
    pub fd: c_int,
    pub events: i16,
    pub revents: i16,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct IoVec {
    base: *mut c_void,
    length: usize,
}

/// glibc's struct dirent on 64-bit Linux. The kernel's record may be shorter than `name`.
#[repr(C)]
struct Dirent {
    inode: u64,
    offset: i64,
    length: u16,
    kind: u8,
    name: [c_char; 256],
}

/// glibc's struct statvfs on 64-bit Linux.
#[repr(C)]
#[derive(Default)]
struct StatVfs {
    bsize: u64,
    frsize: u64,
    blocks: u64,
    bfree: u64,
    bavail: u64,
    rest: [u64; 9],
}
const _: () = assert!(size_of::<StatVfs>() == 112);

/// glibc's struct tm.
#[repr(C)]
struct Tm {
    second: c_int,
    minute: c_int,
    hour: c_int,
    day: c_int,
    month: c_int,
    year: c_int,
    weekday: c_int,
    yearday: c_int,
    summer: c_int,
    offset: c_long,
    zone: *const c_char,
}

unsafe extern "C" {
    fn access(path: *const c_char, mode: c_int) -> c_int;
    fn clock_gettime(clock: c_int, out: *mut [i64; 2]) -> c_int;
    fn close(fd: c_int) -> c_int;
    fn closedir(dir: *mut c_void) -> c_int;
    fn dup2(from: c_int, to: c_int) -> c_int;
    fn fcntl(fd: c_int, command: c_int, ...) -> c_int;
    fn fstatvfs(fd: c_int, out: *mut StatVfs) -> c_int;
    fn fdopendir(fd: c_int) -> *mut c_void;
    fn localtime_r(time: *const i64, out: *mut Tm) -> *mut Tm;
    fn openat(dir: c_int, path: *const c_char, flags: c_int, ...) -> c_int;
    fn readlinkat(dir: c_int, path: *const c_char, to: *mut c_char, size: usize) -> isize;
    fn posix_fadvise(fd: c_int, offset: i64, length: i64, advice: c_int) -> c_int;
    fn read(fd: c_int, buffer: *mut c_void, size: usize) -> isize;
    fn preadv(fd: c_int, parts: *const IoVec, count: c_int, offset: i64) -> isize;
    fn readdir(dir: *mut c_void) -> *const Dirent;
    fn geteuid() -> c_uint;
    fn getuid() -> c_uint;
    fn getegid() -> c_uint;
    fn getgid() -> c_uint;
    fn mkostemp(template: *mut c_char, flags: c_int) -> c_int;
    fn poll(fds: *mut PollFd, count: c_ulong, timeout: c_int) -> c_int;
    fn prctl(option: c_int, ...) -> c_int;
    fn eventfd(initval: c_uint, flags: c_int) -> c_int;
    fn inotify_init1(flags: c_int) -> c_int;
    fn inotify_add_watch(fd: c_int, path: *const c_char, mask: u32) -> c_int;
    fn ioctl(fd: c_int, request: c_ulong, ...) -> c_int;
    fn signal(number: c_int, handler: usize) -> usize;
    fn sysconf(name: c_int) -> c_long;
    fn time(out: *mut i64) -> i64;
    fn uname(out: *mut Utsname) -> c_int;
    fn unlink(path: *const c_char) -> c_int;
}

pub fn check(result: c_int) -> io::Result<c_int> {
    if result < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(result)
    }
}

/// `errno` after a C call that failed.
pub fn errno() -> i32 {
    io::Error::last_os_error().raw_os_error().unwrap_or(0)
}

/// The number of an error from the system; `EIO` for one that has none.
pub fn code(error: &io::Error) -> i32 {
    error.raw_os_error().unwrap_or(EIO)
}

/// C's strerror: "No such file or directory".
pub fn strerror(code: i32) -> String {
    let text = io::Error::from_raw_os_error(code).to_string();
    match text.strip_suffix(&format!(" (os error {code})")) {
        Some(plain) => plain.to_owned(),
        None => text,
    }
}

/// Closes `fd` and says whether that worked, which dropping it does not: a network share or a full disk can
/// report a failed write there first.
pub fn close_checked(fd: OwnedFd) -> io::Result<()> {
    // SAFETY: into_raw_fd gives up the descriptor, so nothing closes or uses it after this.
    check(unsafe { close(fd.into_raw_fd()) }).map(drop)
}

const F_GETFD: c_int = 1;
const F_SETFD: c_int = 2;
const F_GETFL: c_int = 3;
const F_SETFL: c_int = 4;
const F_DUPFD_CLOEXEC: c_int = 1030;
const FD_CLOEXEC: c_int = 1;

/// A descriptor that this program's parent left open for it under this number, now closed at an exec. An error when
/// nothing is open there. For numbers from the command line, each asked for once: what it returns owns the descriptor.
pub fn inherited(fd: RawFd) -> io::Result<OwnedFd> {
    // SAFETY: no memory is passed.
    check(unsafe { fcntl(fd, F_GETFD) })?;
    // SAFETY: as above.
    check(unsafe { fcntl(fd, F_SETFD, FD_CLOEXEC) })?;
    // SAFETY: it is open, and the parent left it to this program, where nothing else knows of it.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

pub fn set_nonblocking(fd: RawFd, on: bool) -> io::Result<()> {
    // SAFETY: no memory is passed.
    let flags = check(unsafe { fcntl(fd, F_GETFL) })?;
    let flags = if on {
        flags | O_NONBLOCK
    } else {
        flags & !O_NONBLOCK
    };
    // SAFETY: as above.
    check(unsafe { fcntl(fd, F_SETFL, flags) }).map(drop)
}

/// A copy of `fd` with a number of `least` or more, closed at an exec.
pub fn copy_above(fd: RawFd, least: c_int) -> io::Result<OwnedFd> {
    // SAFETY: no memory is passed.
    let copy = check(unsafe { fcntl(fd, F_DUPFD_CLOEXEC, least) })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(copy) })
}

/// Makes `to` the same open file as `from`, kept at an exec. What `to` was before is closed.
///
/// # Safety
///
/// `to` is a standard descriptor, or one that nothing in this program owns: a forked child's that ends without a drop of what does.
pub unsafe fn copy_to(from: RawFd, to: RawFd) -> io::Result<()> {
    // SAFETY: the caller's.
    check(unsafe { dup2(from, to) }).map(drop)
}

/// The user this process runs as.
pub fn real_user() -> u32 {
    // SAFETY: no arguments, and it cannot fail.
    unsafe { getuid() }
}

/// The group this process runs as.
pub fn real_group() -> u32 {
    // SAFETY: no arguments, and it cannot fail.
    unsafe { getgid() }
}

pub fn effective_ids() -> (u32, u32) {
    // SAFETY: neither can fail or touches memory.
    unsafe { (geteuid(), getegid()) }
}

/// C's poll, tried again after a signal. `timeout_ms` below 0 waits forever.
pub fn poll_fds(fds: &mut [PollFd], timeout_ms: i32) -> io::Result<usize> {
    loop {
        // SAFETY: the pointer and the count are the slice's, which the kernel writes `revents` of.
        match check(unsafe { poll(fds.as_mut_ptr(), fds.len() as c_ulong, timeout_ms) }) {
            Ok(n) => return Ok(n as usize),
            Err(e) if e.raw_os_error() == Some(EINTR) => {}
            Err(e) => return Err(e),
        }
    }
}

/// A non-blocking eventfd at 0.
pub fn event_fd() -> io::Result<OwnedFd> {
    // SAFETY: no memory is passed.
    let fd = check(unsafe { eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK) })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

/// A non-blocking inotify descriptor.
pub fn inotify() -> io::Result<OwnedFd> {
    // SAFETY: no memory is passed.
    let fd = check(unsafe { inotify_init1(O_CLOEXEC | O_NONBLOCK) })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

pub fn inotify_add(fd: RawFd, path: &[u8], mask: u32) -> io::Result<i32> {
    let path = c_string(path)?;
    // SAFETY: `path` is a string with its NUL that lives through the call.
    check(unsafe { inotify_add_watch(fd, path.as_ptr(), mask) })
}

/// A string for C. Bytes with a NUL in them are no name of a file: `EINVAL`.
pub fn c_string(bytes: &[u8]) -> io::Result<CString> {
    CString::new(bytes).map_err(|_| io::Error::from_raw_os_error(EINVAL))
}

/// One ioctl, as C's function returns it, with `errno` set on -1. Tried again after a signal and while the
/// driver says EAGAIN, as libdrm's drmIoctl does.
///
/// # Safety
///
/// `arg` is what the driver behind `fd` takes for `request`: null, or a pointer to that request's struct,
/// whose own pointers and counts name memory the driver may read and write.
pub unsafe fn ioctl_retry(fd: RawFd, request: c_ulong, arg: *mut c_void) -> c_int {
    loop {
        // SAFETY: the caller's.
        let r = unsafe { ioctl(fd, request, arg) };
        if r != -1 || !matches!(errno(), EINTR | EAGAIN) {
            return r;
        }
    }
}

/// Undoes what Rust's start does to SIGPIPE: a program whose reader went away ends quietly, as one in C
/// does, and what it starts inherits that. The first call of each program's main.
pub fn default_sigpipe() {
    // SAFETY: SIG_DFL (0) is no function, and no other thread is there yet to race with.
    unsafe { signal(SIGPIPE, 0) };
}

const UTSNAME_FIELD: usize = 65;

#[repr(C)]
struct Utsname {
    sysname: [c_char; UTSNAME_FIELD],
    nodename: [c_char; UTSNAME_FIELD],
    release: [c_char; UTSNAME_FIELD],
    version: [c_char; UTSNAME_FIELD],
    machine: [c_char; UTSNAME_FIELD],
    domainname: [c_char; UTSNAME_FIELD],
}

/// uname's release: the kernel's version.
pub fn kernel_release() -> Option<Vec<u8>> {
    // SAFETY: the struct is only bytes, for which zero is a value.
    let mut u: Utsname = unsafe { std::mem::zeroed() };
    // SAFETY: the kernel writes one struct utsname, six fields of 65 bytes.
    if unsafe { uname(&mut u) } != 0 {
        return None;
    }
    // SAFETY: the kernel ends each field with a NUL, and the struct began as zeros.
    Some(
        unsafe { CStr::from_ptr(u.release.as_ptr()) }
            .to_bytes()
            .to_vec(),
    )
}

const CLOCK_MONOTONIC: c_int = 1;
const CLOCK_BOOTTIME: c_int = 7;

/// A clock's seconds and nanoseconds.
fn read_clock(clock: c_int) -> [i64; 2] {
    let mut t = [0; 2];
    // SAFETY: a struct timespec is two 64-bit numbers here, which the call writes.
    unsafe { clock_gettime(clock, &mut t) };
    t
}

/// A clock in milliseconds that only goes forward, the time asleep left out (CLOCK_MONOTONIC).
pub fn monotonic_ms() -> i64 {
    let [seconds, nanoseconds] = read_clock(CLOCK_MONOTONIC);
    seconds * 1000 + nanoseconds / 1_000_000
}

/// Milliseconds since the kernel's start, the time asleep counted (CLOCK_BOOTTIME).
pub fn boot_ms() -> i64 {
    let [seconds, nanoseconds] = read_clock(CLOCK_BOOTTIME);
    seconds * 1000 + nanoseconds / 1_000_000
}

/// The same in seconds.
pub fn seconds_up() -> f64 {
    let [seconds, nanoseconds] = read_clock(CLOCK_BOOTTIME);
    seconds as f64 + nanoseconds as f64 / 1e9
}

/// Whether something is there under `path`, which this program may reach.
pub fn exists(path: &CStr) -> bool {
    // SAFETY: a string with its NUL; F_OK is 0.
    unsafe { access(path.as_ptr(), 0) == 0 }
}

/// openat, for a file that is there already: `path` in the folder `dir`, or in [`AT_FDCWD`].
pub fn open_at(dir: RawFd, path: &CStr, flags: c_int) -> io::Result<OwnedFd> {
    // SAFETY: a string with its NUL; no mode is needed as nothing is made.
    let fd = check(unsafe { openat(dir, path.as_ptr(), flags | O_CLOEXEC) })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

/// Where the link that `link` is open on leads (with [`O_PATH`] and [`O_NOFOLLOW`]), at most 4095 bytes.
pub fn read_link(link: &File) -> io::Result<Vec<u8>> {
    let mut to = vec![0; 4096];
    // SAFETY: an empty string with its NUL, which names the descriptor itself, and a buffer with its size.
    let n = unsafe {
        readlinkat(
            link.as_raw_fd(),
            c"".as_ptr(),
            to.as_mut_ptr().cast(),
            to.len(),
        )
    };
    match usize::try_from(n) {
        Err(_) => Err(io::Error::last_os_error()),
        Ok(n) if n == to.len() => Err(io::Error::from_raw_os_error(ENAMETOOLONG)),
        Ok(n) => {
            to.truncate(n);
            Ok(to)
        }
    }
}

/// How full a partition is, in bytes.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Room {
    /// what a user other than root may still write
    pub free: u64,
    pub total: u64,
}

/// How full the partition is that `file` is on.
pub fn partition_room(file: &File) -> io::Result<Room> {
    let mut s = StatVfs::default();
    // SAFETY: an open descriptor, and one struct statvfs, which the call writes.
    check(unsafe { fstatvfs(file.as_raw_fd(), &mut s) })?;
    Ok(Room {
        free: s.bavail.saturating_mul(s.frsize),
        total: s.blocks.saturating_mul(s.frsize),
    })
}

/// A new file in the folder `dir`, open for reading and writing, whose name (`prefix` and six characters) is already
/// gone: nothing is left of it however this process ends.
pub fn unlinked_file(dir: &[u8], prefix: &str) -> io::Result<File> {
    let template = [dir, b"/", prefix.as_bytes(), b"XXXXXX"].concat();
    let mut path = c_string(&template)?.into_bytes_with_nul();
    // SAFETY: a string with its NUL that ends in six X, which the call replaces.
    let fd = check(unsafe { mkostemp(path.as_mut_ptr().cast(), O_CLOEXEC) })?;
    // SAFETY: a new descriptor that nothing else owns.
    let file = unsafe { File::from_raw_fd(fd) };
    // SAFETY: the same string, now the file's path.
    check(unsafe { unlink(path.as_ptr().cast()) })?;
    Ok(file)
}

/// No core file of this process, and no look into its memory by another of the same user: for one that knows a
/// password.
pub fn keep_memory_private() {
    const PR_SET_DUMPABLE: c_int = 4;
    // SAFETY: numbers only.
    unsafe {
        prctl(
            PR_SET_DUMPABLE,
            0 as c_ulong,
            0 as c_ulong,
            0 as c_ulong,
            0 as c_ulong,
        )
    };
}

/// Tells the kernel that reads of `fd` follow no order, so it reads what is asked for and nothing beyond it.
pub fn advise_random(fd: RawFd) {
    const POSIX_FADV_RANDOM: c_int = 1;
    // SAFETY: no memory is passed.
    unsafe { posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM) };
}

/// One read. For a descriptor that is no std type's; end of file is 0.
pub fn read_some(fd: RawFd, buffer: &mut [u8]) -> io::Result<usize> {
    // SAFETY: the pointer and the size are the slice's, which the kernel writes into.
    let n = unsafe { read(fd, buffer.as_mut_ptr().cast(), buffer.len()) };
    usize::try_from(n).map_err(|_| io::Error::last_os_error())
}

/// The most parts of one [`read_and_drop`].
pub const MOST_PARTS: usize = 16;

/// Reads `length` bytes at `offset` as one request, every part of it into the same `buffer`: for the kernel's cache
/// alone. `MOST_PARTS` buffers' worth at most; returns the bytes read.
pub fn read_and_drop(
    fd: RawFd,
    buffer: &mut [u8],
    offset: u64,
    length: usize,
) -> io::Result<usize> {
    let mut parts = [IoVec {
        base: buffer.as_mut_ptr().cast(),
        length: buffer.len(),
    }; MOST_PARTS];
    let whole = (length / buffer.len()).min(MOST_PARTS);
    let mut count = whole;
    if whole < MOST_PARTS && !length.is_multiple_of(buffer.len()) {
        parts[whole].length = length % buffer.len();
        count += 1;
    }
    let offset = i64::try_from(offset).map_err(|_| io::Error::from_raw_os_error(EINVAL))?;
    // SAFETY: each of the `count` parts is within `buffer`, which the kernel may write in any order.
    let n = unsafe { preadv(fd, parts.as_ptr(), count as c_int, offset) };
    usize::try_from(n).map_err(|_| io::Error::last_os_error())
}

/// The names in an open folder, in the kernel's order, "." and ".." among them. std's read_dir takes only a path.
pub struct Names(std::ptr::NonNull<c_void>);

impl Names {
    pub fn new(folder: OwnedFd) -> io::Result<Self> {
        // SAFETY: an open descriptor, which the DIR owns from here on when the call works.
        match std::ptr::NonNull::new(unsafe { fdopendir(folder.as_raw_fd()) }) {
            Some(dir) => {
                let _ = folder.into_raw_fd();
                Ok(Self(dir))
            }
            None => Err(io::Error::last_os_error()),
        }
    }
}

impl Iterator for Names {
    type Item = CString;

    fn next(&mut self) -> Option<CString> {
        // SAFETY: the DIR is open until the drop, and nothing else uses it.
        let entry = unsafe { readdir(self.0.as_ptr()) };
        if entry.is_null() {
            return None;
        }
        // SAFETY: the entry is there until the next readdir, and its name ends with a NUL. The pointer is made without
        // a reference to the whole struct, whose end the kernel's record may not have.
        let name = unsafe { CStr::from_ptr((&raw const (*entry).name).cast()) };
        Some(name.to_owned())
    }
}

impl Drop for Names {
    fn drop(&mut self) {
        // SAFETY: open until here, and closed once.
        unsafe { closedir(self.0.as_ptr()) };
    }
}

/// Clock ticks in a second, as /proc counts processor time.
pub fn clock_ticks() -> Option<i64> {
    const SC_CLK_TCK: c_int = 2;
    // SAFETY: no memory is passed.
    Some(unsafe { sysconf(SC_CLK_TCK) }).filter(|hz| *hz > 0)
}

/// Today's date where the device is: year, month and day.
pub fn today() -> Option<(i32, i32, i32)> {
    // SAFETY: a struct tm is numbers and a pointer, for which zero is a value.
    let mut out: Tm = unsafe { std::mem::zeroed() };
    // SAFETY: time writes nothing when given null, and localtime_r one struct tm.
    let done = unsafe {
        let now = time(std::ptr::null_mut());
        localtime_r(&now, &mut out)
    };
    (!done.is_null()).then_some((out.year + 1900, out.month + 1, out.day))
}
