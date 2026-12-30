// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The kernel's and the C library's calls that thimsy-swap alone makes, each behind a function that is safe to call.
//! rust/abi.sh holds the numbers and the structs against the headers.

use std::ffi::{CStr, c_char, c_int, c_long, c_uint, c_ulong, c_void};
use std::fs::File;
use std::io;
use std::mem::offset_of;
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};
use std::sync::atomic::{AtomicBool, Ordering};

use thimsy_base::process::{SIGINT, SIGTERM, SignalSet};
use thimsy_base::sys::{O_CLOEXEC, c_string, errno};

use crate::sys::Outcome;

pub const ENXIO: i32 = 6;
pub const ENOSYS: i32 = 38;
pub const EOPNOTSUPP: i32 = 95;
pub const EMEDIUMTYPE: i32 = 124;

pub const O_RDWR: c_int = 0o2;
pub const O_CREAT: c_int = 0o100;
pub const O_EXCL: c_int = 0o200;
pub const AT_REMOVEDIR: c_int = 0x200;
const AT_EMPTY_PATH: c_int = 0x1000;
const OPEN_TREE_CLONE: c_int = 1;
const SYS_OPEN_TREE: c_long = 428;

const MS_RDONLY: c_ulong = 1;
const MS_NOSUID: c_ulong = 2;
const MS_NODEV: c_ulong = 4;
const MS_NOEXEC: c_ulong = 8;
pub const MNT_DETACH: c_int = 2;
pub const UMOUNT_NOFOLLOW: c_int = 8;
pub const EXFAT_SUPER_MAGIC: i64 = 0x2011_BAB0;

/// linux/msdos_fs.h, which exFAT answers as well.
const FAT_IOCTL_GET_ATTRIBUTES: c_ulong = 0x8004_7210;
const FAT_IOCTL_SET_ATTRIBUTES: c_ulong = 0x4004_7211;
const ATTR_HIDDEN: u32 = 2;
const ATTR_SYS: u32 = 4;

const LOOP_CTL_GET_FREE: c_ulong = 0x4C82;
const LOOP_CONFIGURE: c_ulong = 0x4C0A;
const LOOP_SET_CAPACITY: c_ulong = 0x4C07;
const LOOP_GET_STATUS64: c_ulong = 0x4C05;
const LOOP_CLR_FD: c_ulong = 0x4C01;
const LO_FLAGS_AUTOCLEAR: u32 = 4;
const LO_FLAGS_DIRECT_IO: u32 = 16;
const BLKDISCARD: c_ulong = 0x1277;

pub const DM_LIST_DEVICES: c_ulong = 0xC138_FD02;
pub const DM_DEV_CREATE: c_ulong = 0xC138_FD03;
pub const DM_DEV_REMOVE: c_ulong = 0xC138_FD04;
pub const DM_DEV_SUSPEND: c_ulong = 0xC138_FD06;
pub const DM_TABLE_LOAD: c_ulong = 0xC138_FD09;
pub const DM_TABLE_CLEAR: c_ulong = 0xC138_FD0A;
pub const DM_TABLE_STATUS: c_ulong = 0xC138_FD0C;
pub const DM_VERSION_MAJOR: u32 = 4;
pub const DM_READONLY_FLAG: u32 = 1;
pub const DM_STATUS_TABLE_FLAG: u32 = 0x10;
pub const DM_INACTIVE_PRESENT_FLAG: u32 = 0x40;
pub const DM_BUFFER_FULL_FLAG: u32 = 0x100;
pub const DM_SKIP_LOCKFS_FLAG: u32 = 0x400;
pub const DM_NOFLUSH_FLAG: u32 = 0x800;
pub const DM_SECURE_DATA_FLAG: u32 = 0x8000;
pub const DM_DEFERRED_REMOVE: u32 = 0x2_0000;

#[cfg(target_arch = "aarch64")]
const SYS_ADD_KEY: c_long = 217;
#[cfg(target_arch = "aarch64")]
const SYS_KEYCTL: c_long = 219;
#[cfg(target_arch = "x86_64")]
const SYS_ADD_KEY: c_long = 248;
#[cfg(target_arch = "x86_64")]
const SYS_KEYCTL: c_long = 250;
const KEY_SPEC_PROCESS_KEYRING: c_long = -2;
const KEYCTL_REVOKE: c_long = 3;

const MCL_CURRENT: c_int = 1;
const MCL_FUTURE: c_int = 2;
const SC_PAGESIZE: c_int = 30;

/// linux/dm-ioctl.h: what each request to device mapper begins with. The requests are put together from bytes
/// (device_mapper.rs), so this, [`DmTargetSpec`] and [`DmNameList`] only say where the members are.
#[repr(C)]
pub struct DmIoctl {
    pub version: [u32; 3],
    pub data_size: u32,
    pub data_start: u32,
    pub target_count: u32,
    open_count: i32,
    pub flags: u32,
    event_nr: u32,
    padding: u32,
    pub dev: u64,
    pub name: [u8; 128],
    uuid: [u8; 129],
    data: [u8; 7],
}

/// One line of a table, before its parameters.
#[repr(C)]
pub struct DmTargetSpec {
    pub sector_start: u64,
    pub length: u64,
    status: i32,
    pub next: u32,
    pub target_type: [u8; 16],
}

/// One device of the list of them.
#[repr(C)]
pub struct DmNameList {
    pub dev: u64,
    pub next: u32,
    pub name: [u8; 0],
}

/// linux/loop.h: struct loop_info64.
#[repr(C)]
#[derive(Default)]
struct LoopInfo {
    places: [u64; 5],
    numbers: [u32; 3],
    lo_flags: u32,
    lo_file_name: [[u8; 32]; 2],
    crypt_name: [[u8; 32]; 2],
    crypt_key: [u8; 32],
    lo_init: [u64; 2],
}

#[repr(C)]
struct LoopConfig {
    fd: u32,
    block_size: u32,
    info: LoopInfo,
    reserved: [u64; 8],
}

/// glibc's struct statfs on 64-bit Linux.
#[repr(C)]
#[derive(Default)]
pub struct StatFs {
    pub f_type: i64,
    pub f_bsize: i64,
    pub f_blocks: u64,
    f_bfree: u64,
    pub f_bavail: u64,
    rest: [u64; 4],
    pub f_frsize: i64,
    f_flags: i64,
    f_spare: [i64; 4],
}

/// glibc's struct sigaction on 64-bit Linux.
#[repr(C)]
struct SigAction {
    handler: usize,
    sa_mask: SignalSet,
    sa_flags: c_int,
    restorer: usize,
}

/// Checked by rust/abi.sh, which reads these lines.
macro_rules! same_in_c {
    ($rust:ty, $c:ident, $member:ident, $place:expr) => {
        const _: () = assert!(offset_of!($rust, $member) == $place);
    };
}
same_in_c!(DmIoctl, dm_ioctl, version, 0);
same_in_c!(DmIoctl, dm_ioctl, data_size, 12);
same_in_c!(DmIoctl, dm_ioctl, data_start, 16);
same_in_c!(DmIoctl, dm_ioctl, target_count, 20);
same_in_c!(DmIoctl, dm_ioctl, flags, 28);
same_in_c!(DmIoctl, dm_ioctl, dev, 40);
same_in_c!(DmIoctl, dm_ioctl, name, 48);
same_in_c!(DmTargetSpec, dm_target_spec, sector_start, 0);
same_in_c!(DmTargetSpec, dm_target_spec, length, 8);
same_in_c!(DmTargetSpec, dm_target_spec, next, 20);
same_in_c!(DmTargetSpec, dm_target_spec, target_type, 24);
same_in_c!(DmNameList, dm_name_list, dev, 0);
same_in_c!(DmNameList, dm_name_list, next, 8);
same_in_c!(DmNameList, dm_name_list, name, 12);
same_in_c!(LoopInfo, loop_info64, lo_flags, 52);
same_in_c!(LoopInfo, loop_info64, lo_file_name, 56);
same_in_c!(LoopInfo, loop_info64, lo_init, 216);
same_in_c!(LoopConfig, loop_config, fd, 0);
same_in_c!(LoopConfig, loop_config, block_size, 4);
same_in_c!(LoopConfig, loop_config, info, 8);
same_in_c!(StatFs, statfs, f_type, 0);
same_in_c!(StatFs, statfs, f_bsize, 8);
same_in_c!(StatFs, statfs, f_blocks, 16);
same_in_c!(StatFs, statfs, f_bavail, 32);
same_in_c!(StatFs, statfs, f_frsize, 72);
same_in_c!(SigAction, sigaction, sa_mask, 8);
same_in_c!(SigAction, sigaction, sa_flags, 136);
const _: () = assert!(size_of::<DmIoctl>() == 312 && size_of::<DmTargetSpec>() == 40);
const _: () = assert!(size_of::<LoopInfo>() == 232 && size_of::<LoopConfig>() == 304);
const _: () = assert!(size_of::<StatFs>() == 120 && size_of::<SigAction>() == 152);

unsafe extern "C" {
    fn explicit_bzero(memory: *mut c_void, size: usize);
    fn fallocate(fd: c_int, mode: c_int, offset: i64, length: i64) -> c_int;
    fn fstatfs(fd: c_int, out: *mut StatFs) -> c_int;
    fn getrandom(buffer: *mut c_void, size: usize, flags: c_uint) -> isize;
    fn ioctl(fd: c_int, request: c_ulong, ...) -> c_int;
    fn mkdirat(dir: c_int, path: *const c_char, mode: c_uint) -> c_int;
    fn mlockall(flags: c_int) -> c_int;
    fn mount(
        source: *const c_char,
        target: *const c_char,
        kind: *const c_char,
        flags: c_ulong,
        data: *const c_void,
    ) -> c_int;
    fn nanosleep(time: *const [i64; 2], left: *mut [i64; 2]) -> c_int;
    fn openat(dir: c_int, path: *const c_char, flags: c_int, ...) -> c_int;
    fn sigaction(number: c_int, action: *const SigAction, old: *mut SigAction) -> c_int;
    fn swapoff(path: *const c_char) -> c_int;
    fn swapon(path: *const c_char, flags: c_int) -> c_int;
    fn syscall(number: c_long, ...) -> c_long;
    fn sysconf(name: c_int) -> c_long;
    fn umask(mask: c_uint) -> c_uint;
    fn umount2(path: *const c_char, flags: c_int) -> c_int;
    fn unlinkat(dir: c_int, path: *const c_char, flags: c_int) -> c_int;
}

/// What a C call returned: below 0 it failed, and errno has why.
fn done(result: impl Into<i64>) -> Outcome<i64> {
    match result.into() {
        value if value < 0 => Err(errno()),
        value => Ok(value),
    }
}

/// A descriptor that a call has just returned.
///
/// # Safety
///
/// Nothing else owns it.
unsafe fn owned(result: impl Into<i64>) -> Outcome<File> {
    let fd = done(result)? as c_int;
    // SAFETY: the caller's.
    Ok(File::from(unsafe { OwnedFd::from_raw_fd(fd) }))
}

// ---- This program ----

static STOPPED: AtomicBool = AtomicBool::new(false);

extern "C" fn on_signal(_: c_int) {
    STOPPED.store(true, Ordering::Relaxed);
}

/// SIGTERM and SIGINT only set [`stopped`], and end the call that waits: a swapoff then ends with EINTR and the area
/// stays in use (no SA_RESTART).
pub fn stop_on_signals() {
    let action = SigAction {
        handler: on_signal as *const () as usize,
        sa_mask: SignalSet::new(&[]),
        sa_flags: 0,
        restorer: 0,
    };
    for number in [SIGTERM, SIGINT] {
        // SAFETY: a whole struct, and a handler that only stores to an atomic. The old action is not asked for.
        unsafe { sigaction(number, &action, std::ptr::null_mut()) };
    }
}

pub fn stopped() -> bool {
    STOPPED.load(Ordering::Relaxed)
}

/// A signal ends it.
pub fn sleep_ms(ms: i64) {
    let time = [ms / 1000, ms % 1000 * 1_000_000];
    // SAFETY: a struct timespec is two 64-bit numbers here; what is left is not asked for.
    unsafe { nanosleep(&time, std::ptr::null_mut()) };
}

/// Files that this program makes are its user's alone.
pub fn private_files() {
    // SAFETY: a number.
    unsafe { umask(0o77) };
}

/// All of this program's memory stays in memory.
pub fn lock_memory() {
    // SAFETY: numbers only.
    unsafe { mlockall(MCL_CURRENT | MCL_FUTURE) };
}

pub fn page_size() -> usize {
    // SAFETY: a number.
    unsafe { sysconf(SC_PAGESIZE) as usize }
}

// ---- Files ----

/// openat, with the mode that a new file gets.
pub fn open_in(folder: &File, name: &CStr, flags: c_int, mode: c_uint) -> Outcome<File> {
    // SAFETY: a string with its NUL; the descriptor is new.
    unsafe {
        owned(openat(
            folder.as_raw_fd(),
            name.as_ptr(),
            flags | O_CLOEXEC,
            mode,
        ))
    }
}

pub fn make_folder_in(folder: &File, name: &CStr, mode: c_uint) -> Outcome {
    // SAFETY: a string with its NUL.
    done(unsafe { mkdirat(folder.as_raw_fd(), name.as_ptr(), mode) }).map(drop)
}

/// unlinkat: with [`AT_REMOVEDIR`] a folder.
pub fn remove_in(folder: &File, name: &CStr, flags: c_int) -> Outcome {
    // SAFETY: a string with its NUL.
    done(unsafe { unlinkat(folder.as_raw_fd(), name.as_ptr(), flags) }).map(drop)
}

/// Blocks for the first `bytes` of the file, which is as long as that then.
pub fn allocate(file: &File, bytes: i64) -> Outcome {
    // SAFETY: numbers only.
    done(unsafe { fallocate(file.as_raw_fd(), 0, 0, bytes) }).map(drop)
}

/// Hidden and a system file, for Windows, and for anything that honours it here. Nothing on another file system.
pub fn hide(file: &File) {
    const BOTH: u32 = ATTR_HIDDEN | ATTR_SYS;
    let mut attributes = 0u32;
    // SAFETY: the request writes one u32.
    let known = unsafe {
        ioctl(
            file.as_raw_fd(),
            FAT_IOCTL_GET_ATTRIBUTES,
            &raw mut attributes,
        )
    };
    if known != 0 || attributes & BOTH == BOTH {
        return;
    }
    attributes |= BOTH;
    // SAFETY: the request reads one u32.
    unsafe {
        ioctl(
            file.as_raw_fd(),
            FAT_IOCTL_SET_ATTRIBUTES,
            &raw const attributes,
        )
    };
}

// ---- Mounts ----

/// A copy of the mount at the open folder, without what is mounted on it.
pub fn copy_of_mount(at: &File) -> Outcome<File> {
    let flags = OPEN_TREE_CLONE | AT_EMPTY_PATH | O_CLOEXEC;
    // SAFETY: an empty string with its NUL, which names the descriptor itself; the descriptor returned is new.
    unsafe {
        owned(syscall(
            SYS_OPEN_TREE,
            c_long::from(at.as_raw_fd()),
            c"".as_ptr(),
            c_long::from(flags),
        ))
    }
}

pub fn file_system(file: &File) -> Outcome<StatFs> {
    let mut out = StatFs::default();
    // SAFETY: the call writes one struct statfs.
    done(unsafe { fstatfs(file.as_raw_fd(), &mut out) })?;
    Ok(out)
}

/// A tmpfs that nothing can be written to, run from or made a device in.
pub fn mount_empty(at: &CStr, options: &CStr) -> Outcome {
    let (tmpfs, flags) = (
        c"tmpfs".as_ptr(),
        MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC,
    );
    // SAFETY: strings with their NULs, the options as tmpfs takes them.
    done(unsafe { mount(tmpfs, at.as_ptr(), tmpfs, flags, options.as_ptr().cast()) }).map(drop)
}

pub fn unmount(at: &CStr, flags: c_int) -> Outcome {
    // SAFETY: a string with its NUL.
    done(unsafe { umount2(at.as_ptr(), flags) }).map(drop)
}

/// A path for one of these calls. One with a NUL in it is no path: EINVAL.
pub fn c_path(path: &[u8]) -> Outcome<std::ffi::CString> {
    c_string(path).map_err(|e| thimsy_base::sys::code(&e))
}

// ---- The key ----

/// Random bytes as a "logon" key of this process, which no program can read back. Its number.
pub fn make_key(description: &CStr, bytes: usize) -> Outcome<i64> {
    let mut key = [0u8; 64];
    let mut have = 0;
    while have < bytes {
        let rest = key.get_mut(have..bytes).ok_or(thimsy_base::sys::EINVAL)?;
        // SAFETY: the pointer and the size are the slice's.
        match done(unsafe { getrandom(rest.as_mut_ptr().cast(), rest.len(), 0) } as i64) {
            Ok(n) => have += n as usize,
            Err(thimsy_base::sys::EINTR) => {}
            Err(e) => return Err(e),
        }
    }
    // SAFETY: strings with their NULs, and `bytes` bytes of the key, which the loop above kept inside it.
    let made = done(unsafe {
        let (kind, name, data) = (c"logon".as_ptr(), description.as_ptr(), key.as_ptr());
        syscall(
            SYS_ADD_KEY,
            kind,
            name,
            data,
            bytes,
            KEY_SPEC_PROCESS_KEYRING,
        )
    });
    // SAFETY: the pointer and the size are the array's.
    unsafe { explicit_bzero(key.as_mut_ptr().cast(), key.len()) };
    made
}

pub fn revoke_key(key: i64) {
    // SAFETY: numbers only.
    unsafe { syscall(SYS_KEYCTL, KEYCTL_REVOKE, key) };
}

// ---- Device mapper ----

/// One request, which `request` holds from its [`DmIoctl`] on. The kernel writes its answer over it.
pub fn device_mapper(control: &File, call: c_ulong, request: &mut [u8]) -> Outcome {
    let size = u32::try_from(request.len()).map_err(|_| thimsy_base::sys::EINVAL)?;
    let place = offset_of!(DmIoctl, data_size);
    if request.len() < size_of::<DmIoctl>() {
        return Err(thimsy_base::sys::EINVAL);
    }
    request[place..place + 4].copy_from_slice(&size.to_ne_bytes());
    // SAFETY: the kernel reads and writes as many bytes as data_size says, which is the slice's length.
    done(unsafe { ioctl(control.as_raw_fd(), call, request.as_mut_ptr()) }).map(drop)
}

// ---- The loop device ----

/// A number that no file has now.
pub fn free_loop(control: &File) -> Outcome<u32> {
    // SAFETY: the request has no argument.
    done(unsafe { ioctl(control.as_raw_fd(), LOOP_CTL_GET_FREE) }).map(|n| n as u32)
}

fn loop_status(device: &File) -> Outcome<LoopInfo> {
    let mut info = LoopInfo::default();
    // SAFETY: the request writes one struct loop_info64.
    done(unsafe { ioctl(device.as_raw_fd(), LOOP_GET_STATUS64, &raw mut info) })?;
    Ok(info)
}

/// Puts the file behind the device, in blocks of 4 KiB, until nothing holds the device any more. EOPNOTSUPP where the
/// kernel would go through the page cache: each page would be held twice, and writing would need the memory that is
/// short.
pub fn loop_configure(device: &File, file: &File) -> Outcome {
    let name = b"thimsy-swap";
    let mut info = LoopInfo {
        lo_flags: LO_FLAGS_AUTOCLEAR | LO_FLAGS_DIRECT_IO,
        ..Default::default()
    };
    info.lo_file_name[0][..name.len()].copy_from_slice(name);
    let config = LoopConfig {
        fd: file.as_raw_fd() as u32,
        block_size: 4096,
        info,
        reserved: [0; 8],
    };
    // SAFETY: the request reads one struct loop_config.
    done(unsafe { ioctl(device.as_raw_fd(), LOOP_CONFIGURE, &raw const config) })?;
    if loop_status(device)?.lo_flags & LO_FLAGS_DIRECT_IO != 0 {
        return Ok(());
    }
    // SAFETY: the request's argument is not used.
    unsafe { ioctl(device.as_raw_fd(), LOOP_CLR_FD, 0 as c_ulong) };
    Err(EOPNOTSUPP)
}

/// The device takes its file's size.
pub fn loop_fit(device: &File) -> Outcome {
    // SAFETY: the request's argument is not used.
    done(unsafe { ioctl(device.as_raw_fd(), LOOP_SET_CAPACITY, 0 as c_ulong) }).map(drop)
}

/// A file is behind it.
pub fn loop_bound(device: &File) -> bool {
    loop_status(device).is_ok()
}

// ---- The swap area ----

pub fn swap_on(device: &CStr) -> Outcome {
    // SAFETY: a string with its NUL.
    done(unsafe { swapon(device.as_ptr(), 0) }).map(drop)
}

pub fn swap_off(device: &CStr) -> Outcome {
    // SAFETY: a string with its NUL.
    done(unsafe { swapoff(device.as_ptr()) }).map(drop)
}

/// Nothing is kept of the device's first `bytes`.
pub fn discard_start(device: &File, bytes: usize) -> Outcome {
    let range = [0, bytes as u64];
    // SAFETY: the request reads two u64, where from and how much.
    done(unsafe { ioctl(device.as_raw_fd(), BLKDISCARD, range.as_ptr()) }).map(drop)
}

/// The number of an error from the system.
pub fn code(error: io::Error) -> i32 {
    thimsy_base::sys::code(&error)
}
