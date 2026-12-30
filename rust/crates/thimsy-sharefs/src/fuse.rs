// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The mount: libfuse's calls to [`FsCore`]. thimsy-session opened /dev/fuse and mounted it before it wrote "go"; the
//! client serves that descriptor through libfuse's "/dev/fd/N" mount point (libfuse 3.3 and later take the descriptor as
//! it is and mount nothing). One thread, until the kernel ends the session (the mount was taken down and let go) or
//! SIGTERM, SIGINT or SIGHUP arrives.
//!
//! The one file of the crate that knows libfuse, declared here by hand (rust/README.md, no outside crates). Only the
//! parts of its structs that are used are named; rust/abi.sh has the C compiler hold every number against its headers.

#[cfg(test)]
mod tests;

use std::ffi::{CStr, CString, c_char, c_int, c_uint, c_void};
use std::mem::offset_of;
use std::os::fd::RawFd;
use std::ptr::null_mut;
use std::slice;

use thimsy_base::sys::{EINVAL, EIO, ENOMEM};
use thimsy_base::until_nul;

use crate::core::fs_core::{Attributes, FsCore};
use crate::core::types::Result;

/// How long the kernel keeps attributes and names, in seconds (FsCore's own cache keeps them 10 s), and that a name is
/// not there.
const KEPT: f64 = 5.0;
const NOTHING_KEPT: f64 = 1.0;

const O_ACCMODE: c_int = 3;
const O_TRUNC: c_int = 0o1000;

const FUSE_FILL_DIR_PLUS: c_uint = 2;

/// struct fuse_file_info, as far as `fh`; there is more after it, which is never read or copied.
#[repr(C)]
struct FileInfo {
    flags: c_int,
    bits: [c_uint; 2],
    fh: u64,
}

/// struct fuse_config, as far as `auto_cache`; there is more after it.
#[repr(C)]
struct Config {
    set_gid: c_int,
    gid: c_uint,
    set_uid: c_int,
    uid: c_uint,
    set_mode: c_int,
    umask: c_uint,
    entry_timeout: f64,
    negative_timeout: f64,
    attr_timeout: f64,
    intr: c_int,
    intr_signal: c_int,
    remember: c_int,
    hard_remove: c_int,
    use_ino: c_int,
    readdir_ino: c_int,
    direct_io: c_int,
    kernel_cache: c_int,
    auto_cache: c_int,
}

/// struct fuse_context, as far as `private_data`.
#[repr(C)]
struct Context {
    fuse: *mut c_void,
    uid: c_uint,
    gid: c_uint,
    pid: c_int,
    private_data: *mut c_void,
}

#[repr(C)]
struct Args {
    argc: c_int,
    argv: *mut *mut c_char,
    allocated: c_int,
}

/// nlink_t
#[cfg(target_arch = "x86_64")]
type Links = u64;
#[cfg(target_arch = "aarch64")]
type Links = u32;

/// glibc's struct stat on 64-bit Linux.
#[repr(C)]
#[derive(Default)]
struct Stat {
    st_dev: u64,
    st_ino: u64,
    #[cfg(target_arch = "x86_64")]
    st_nlink: Links,
    st_mode: u32,
    #[cfg(target_arch = "aarch64")]
    st_nlink: Links,
    st_uid: u32,
    st_gid: u32,
    #[cfg(target_arch = "x86_64")]
    pad: u32,
    st_rdev: u64,
    #[cfg(target_arch = "aarch64")]
    pad: u64,
    st_size: i64,
    st_blksize: i64,
    st_blocks: i64,
    st_atim: [i64; 2],
    st_mtim: [i64; 2],
    st_ctim: [i64; 2],
    #[cfg(target_arch = "x86_64")]
    rest: [i64; 3],
    #[cfg(target_arch = "aarch64")]
    rest: [i64; 1],
}

/// glibc's struct statvfs on 64-bit Linux.
#[repr(C)]
#[derive(Default)]
struct StatVfs {
    f_bsize: u64,
    f_frsize: u64,
    f_blocks: u64,
    f_bfree: u64,
    f_bavail: u64,
    f_files: u64,
    f_ffree: u64,
    f_favail: u64,
    f_fsid: u64,
    f_flag: u64,
    f_namemax: u64,
    rest: [u32; 6],
}

type Fill = unsafe extern "C" fn(*mut c_void, *const c_char, *const Stat, i64, c_uint) -> c_int;
type Path = *const c_char;
/// One this client does not have.
type Not = Option<unsafe extern "C" fn()>;

/// struct fuse_operations: libfuse 3.18 has one more at the end, which it takes for null as it is told this one's size.
#[repr(C)]
struct Operations {
    getattr: unsafe extern "C" fn(Path, *mut Stat, *mut FileInfo) -> c_int,
    readlink: Not,
    mknod: Not,
    mkdir: unsafe extern "C" fn(Path, c_uint) -> c_int,
    unlink: unsafe extern "C" fn(Path) -> c_int,
    rmdir: unsafe extern "C" fn(Path) -> c_int,
    symlink: Not,
    rename: unsafe extern "C" fn(Path, Path, c_uint) -> c_int,
    link: Not,
    chmod: unsafe extern "C" fn(Path, c_uint, *mut FileInfo) -> c_int,
    chown: unsafe extern "C" fn(Path, c_uint, c_uint, *mut FileInfo) -> c_int,
    truncate: unsafe extern "C" fn(Path, i64, *mut FileInfo) -> c_int,
    open: unsafe extern "C" fn(Path, *mut FileInfo) -> c_int,
    read: unsafe extern "C" fn(Path, *mut u8, usize, i64, *mut FileInfo) -> c_int,
    write: unsafe extern "C" fn(Path, *const u8, usize, i64, *mut FileInfo) -> c_int,
    statfs: unsafe extern "C" fn(Path, *mut StatVfs) -> c_int,
    flush: unsafe extern "C" fn(Path, *mut FileInfo) -> c_int,
    release: unsafe extern "C" fn(Path, *mut FileInfo) -> c_int,
    fsync: unsafe extern "C" fn(Path, c_int, *mut FileInfo) -> c_int,
    setxattr: Not,
    getxattr: Not,
    listxattr: Not,
    removexattr: Not,
    opendir: Not,
    readdir: unsafe extern "C" fn(Path, *mut c_void, Fill, i64, *mut FileInfo, c_uint) -> c_int,
    releasedir: Not,
    fsyncdir: Not,
    init: unsafe extern "C" fn(*mut c_void, *mut Config) -> *mut c_void,
    destroy: Not,
    access: Not,
    create: unsafe extern "C" fn(Path, c_uint, *mut FileInfo) -> c_int,
    lock: Not,
    utimens: unsafe extern "C" fn(Path, *const [[i64; 2]; 2], *mut FileInfo) -> c_int,
}

/// Where C has a member, for the compiler here and, through rust/abi.sh, for C's: the struct here, C's name, the member,
/// its offset, and aarch64's where that differs.
macro_rules! same_in_c {
    ($rust:ident, $c:ident, $member:ident, $at:literal) => {
        const _: () = assert!(offset_of!($rust, $member) == $at);
    };
    ($rust:ident, $c:ident, $member:ident, $at:literal, $aarch64:literal) => {
        #[cfg(target_arch = "x86_64")]
        same_in_c!($rust, $c, $member, $at);
        #[cfg(target_arch = "aarch64")]
        same_in_c!($rust, $c, $member, $aarch64);
    };
}
same_in_c!(FileInfo, fuse_file_info, flags, 0);
same_in_c!(FileInfo, fuse_file_info, fh, 16);
same_in_c!(Config, fuse_config, entry_timeout, 24);
same_in_c!(Config, fuse_config, negative_timeout, 32);
same_in_c!(Config, fuse_config, attr_timeout, 40);
same_in_c!(Config, fuse_config, hard_remove, 60);
same_in_c!(Config, fuse_config, use_ino, 64);
same_in_c!(Config, fuse_config, kernel_cache, 76);
same_in_c!(Config, fuse_config, auto_cache, 80);
same_in_c!(Context, fuse_context, private_data, 24);
same_in_c!(Args, fuse_args, argv, 8);
same_in_c!(Args, fuse_args, allocated, 16);
same_in_c!(Stat, stat, st_nlink, 16, 20);
same_in_c!(Stat, stat, st_mode, 24, 16);
same_in_c!(Stat, stat, st_uid, 28, 24);
same_in_c!(Stat, stat, st_gid, 32, 28);
same_in_c!(Stat, stat, st_size, 48);
same_in_c!(Stat, stat, st_blocks, 64);
same_in_c!(Stat, stat, st_atim, 72);
same_in_c!(Stat, stat, st_mtim, 88);
same_in_c!(Stat, stat, st_ctim, 104);
same_in_c!(StatVfs, statvfs, f_bsize, 0);
same_in_c!(StatVfs, statvfs, f_frsize, 8);
same_in_c!(StatVfs, statvfs, f_blocks, 16);
same_in_c!(StatVfs, statvfs, f_bfree, 24);
same_in_c!(StatVfs, statvfs, f_bavail, 32);
same_in_c!(StatVfs, statvfs, f_namemax, 80);
same_in_c!(Operations, fuse_operations, getattr, 0);
same_in_c!(Operations, fuse_operations, mkdir, 24);
same_in_c!(Operations, fuse_operations, unlink, 32);
same_in_c!(Operations, fuse_operations, rmdir, 40);
same_in_c!(Operations, fuse_operations, rename, 56);
same_in_c!(Operations, fuse_operations, chmod, 72);
same_in_c!(Operations, fuse_operations, chown, 80);
same_in_c!(Operations, fuse_operations, truncate, 88);
same_in_c!(Operations, fuse_operations, open, 96);
same_in_c!(Operations, fuse_operations, read, 104);
same_in_c!(Operations, fuse_operations, write, 112);
same_in_c!(Operations, fuse_operations, statfs, 120);
same_in_c!(Operations, fuse_operations, flush, 128);
same_in_c!(Operations, fuse_operations, release, 136);
same_in_c!(Operations, fuse_operations, fsync, 144);
same_in_c!(Operations, fuse_operations, readdir, 192);
same_in_c!(Operations, fuse_operations, init, 216);
same_in_c!(Operations, fuse_operations, create, 240);
same_in_c!(Operations, fuse_operations, utimens, 256);
/// And the sizes of the two that this file fills whole.
#[cfg(target_arch = "x86_64")]
const _: () = assert!(size_of::<Stat>() == 144);
#[cfg(target_arch = "aarch64")]
const _: () = assert!(size_of::<Stat>() == 128);
const _: () = assert!(size_of::<StatVfs>() == 112);

#[link(name = "fuse3")]
unsafe extern "C" {
    fn fuse_destroy(f: *mut c_void);
    fn fuse_get_context() -> *mut Context;
    fn fuse_get_session(f: *mut c_void) -> *mut c_void;
    fn fuse_loop(f: *mut c_void) -> c_int;
    fn fuse_mount(f: *mut c_void, mountpoint: *const c_char) -> c_int;
    /// What fuse.h makes of fuse_new. From 3.18 on the library has no name fuse_new to link with.
    fn fuse_new_31(
        args: *mut Args,
        operations: *const Operations,
        size: usize,
        private_data: *mut c_void,
    ) -> *mut c_void;
    fn fuse_opt_add_arg(args: *mut Args, arg: *const c_char) -> c_int;
    fn fuse_opt_free_args(args: *mut Args);
    fn fuse_remove_signal_handlers(session: *mut c_void);
    fn fuse_set_signal_handlers(session: *mut c_void) -> c_int;
    fn fuse_unmount(f: *mut c_void);
}

/// The file system of the call that libfuse makes.
///
/// # Safety
///
/// Only in one of the operations, once each: the one thread has one call at a time, and `serve` lends the file system to
/// libfuse alone.
unsafe fn core<'a>() -> &'a mut FsCore {
    // SAFETY: in an operation libfuse has a context, whose private data is what fuse_new was given.
    unsafe { &mut *(*fuse_get_context()).private_data.cast::<FsCore>() }
}

/// The path of a call. libfuse has none (null) for a call on an open file that has been removed: the handle says which.
///
/// # Safety
///
/// Null, or a string of libfuse's that is there until the operation returns.
unsafe fn name<'a>(path: Path) -> &'a [u8] {
    if path.is_null() {
        return b"";
    }
    // SAFETY: the caller's.
    unsafe { CStr::from_ptr(path) }.to_bytes()
}

/// The handle of a call, 0 for none.
///
/// # Safety
///
/// Null, or libfuse's struct for this call.
unsafe fn handle(info: *const FileInfo) -> u64 {
    if info.is_null() {
        return 0;
    }
    // SAFETY: the caller's.
    unsafe { (*info).fh }
}

fn answer(r: Result<()>) -> c_int {
    r.map_or_else(|e| -e, |()| 0)
}

fn count(r: Result<usize>) -> c_int {
    r.map_or_else(|e| -e, |n| n as c_int)
}

fn stat_of(a: &Attributes) -> Stat {
    Stat {
        st_mode: a.mode,
        st_nlink: a.links as Links,
        st_uid: a.uid,
        st_gid: a.gid,
        st_size: a.size as i64,
        st_blksize: 4096,
        st_blocks: (a.size.wrapping_add(511) / 512) as i64,
        st_atim: [a.mtime, 0],
        st_mtim: [a.mtime, 0],
        st_ctim: [a.mtime, 0],
        ..Stat::default()
    }
}

// The operations. Each is only ever called by libfuse, as fuse.h says: `path` is a string (or null, for a file that was
// removed while open), `info` its struct for the call, never null where an open file is what the call is about, and a
// buffer has the size that comes with it.

unsafe extern "C" fn init(_: *mut c_void, config: *mut Config) -> *mut c_void {
    // SAFETY: libfuse's own two structs, there for the call. Only members of `config` are written, one by one.
    unsafe {
        // The page cache stays while a file's size and time are unchanged.
        (*config).use_ino = 0;
        (*config).entry_timeout = KEPT;
        (*config).attr_timeout = KEPT;
        (*config).negative_timeout = NOTHING_KEPT;
        (*config).hard_remove = 1; // no .fuse_hidden files: an unlinked open file is the client's to keep
        (*config).kernel_cache = 0;
        (*config).auto_cache = 1;
        (*fuse_get_context()).private_data
    }
}

unsafe extern "C" fn getattr(path: Path, out: *mut Stat, info: *mut FileInfo) -> c_int {
    // SAFETY: as above; `out` is a struct stat to fill.
    unsafe {
        match core().getattr(name(path), handle(info)) {
            Ok(a) => {
                out.write(stat_of(&a));
                0
            }
            Err(e) => -e,
        }
    }
}

unsafe extern "C" fn readdir(
    path: Path,
    buffer: *mut c_void,
    fill: Fill,
    _: i64,
    _: *mut FileInfo,
    _: c_uint,
) -> c_int {
    // SAFETY: as above; `fill` takes `buffer`, a name and a struct stat or null, and copies both.
    unsafe {
        let fs = core();
        let entries = match fs.readdir(name(path)) {
            Ok(entries) => entries,
            Err(e) => return -e,
        };
        for own in [c".", c".."] {
            fill(buffer, own.as_ptr(), null_mut(), 0, 0);
        }
        for e in &entries {
            let stat = stat_of(&fs.attributes(e));
            let name = CString::new(until_nul(&e.name)).unwrap_or_default();
            if fill(buffer, name.as_ptr(), &stat, 0, FUSE_FILL_DIR_PLUS) != 0 {
                break;
            }
        }
    }
    0
}

/// # Safety
///
/// `info` is libfuse's struct for this call.
unsafe fn opened(r: Result<u64>, info: *mut FileInfo) -> c_int {
    answer(r.map(|fh| {
        // SAFETY: the caller's.
        unsafe { (*info).fh = fh }
    }))
}

unsafe extern "C" fn open(path: Path, info: *mut FileInfo) -> c_int {
    // SAFETY: as above.
    unsafe {
        let flags = (*info).flags;
        let (write, truncate) = (flags & O_ACCMODE != 0, flags & O_TRUNC != 0);
        opened(core().open(name(path), write, truncate), info)
    }
}

unsafe extern "C" fn create(path: Path, _: c_uint, info: *mut FileInfo) -> c_int {
    // SAFETY: as above.
    unsafe { opened(core().create(name(path)), info) }
}

unsafe extern "C" fn read(
    _: Path,
    buffer: *mut u8,
    size: usize,
    off: i64,
    info: *mut FileInfo,
) -> c_int {
    let Ok(off) = u64::try_from(off) else {
        return -EINVAL;
    };
    // SAFETY: as above. The buffer is new memory, which is given a value before it is a slice.
    unsafe {
        buffer.write_bytes(0, size);
        let buffer = slice::from_raw_parts_mut(buffer, size);
        count(core().read((*info).fh, buffer, off))
    }
}

unsafe extern "C" fn write(
    _: Path,
    data: *const u8,
    size: usize,
    off: i64,
    info: *mut FileInfo,
) -> c_int {
    let Ok(off) = u64::try_from(off) else {
        return -EINVAL;
    };
    // SAFETY: as above.
    unsafe {
        let data = slice::from_raw_parts(data, size);
        count(core().write((*info).fh, data, off))
    }
}

unsafe extern "C" fn truncate(path: Path, size: i64, info: *mut FileInfo) -> c_int {
    let Ok(size) = u64::try_from(size) else {
        return -EINVAL;
    };
    // SAFETY: as above.
    unsafe { answer(core().truncate(name(path), size, handle(info))) }
}

unsafe extern "C" fn flush(_: Path, info: *mut FileInfo) -> c_int {
    // SAFETY: as above.
    unsafe { answer(core().flush((*info).fh)) }
}

unsafe extern "C" fn fsync(_: Path, _: c_int, info: *mut FileInfo) -> c_int {
    // SAFETY: as above.
    unsafe { answer(core().flush((*info).fh)) }
}

unsafe extern "C" fn release(_: Path, info: *mut FileInfo) -> c_int {
    // SAFETY: as above.
    unsafe { answer(core().release((*info).fh)) }
}

unsafe extern "C" fn mkdir(path: Path, _: c_uint) -> c_int {
    // SAFETY: as above.
    unsafe { answer(core().mkdir(name(path))) }
}

unsafe extern "C" fn unlink(path: Path) -> c_int {
    // SAFETY: as above.
    unsafe { answer(core().unlink(name(path))) }
}

unsafe extern "C" fn rmdir(path: Path) -> c_int {
    // SAFETY: as above.
    unsafe { answer(core().rmdir(name(path))) }
}

unsafe extern "C" fn rename(from: Path, to: Path, flags: c_uint) -> c_int {
    // SAFETY: as above.
    unsafe { answer(core().rename(name(from), name(to), flags)) }
}

// The servers keep no modes, owners or times the client could set: accepted, changing nothing.

unsafe extern "C" fn chmod(_: Path, _: c_uint, _: *mut FileInfo) -> c_int {
    0
}

unsafe extern "C" fn chown(_: Path, _: c_uint, _: c_uint, _: *mut FileInfo) -> c_int {
    0
}

unsafe extern "C" fn utimens(_: Path, _: *const [[i64; 2]; 2], _: *mut FileInfo) -> c_int {
    0
}

unsafe extern "C" fn statfs(_: Path, out: *mut StatVfs) -> c_int {
    const BLOCK: u64 = 4096;
    // SAFETY: as above; `out` is a struct statvfs to fill.
    unsafe {
        let space = core().statfs();
        out.write(StatVfs {
            f_bsize: BLOCK,
            f_frsize: BLOCK,
            f_blocks: space.total / BLOCK,
            f_bfree: space.available / BLOCK,
            f_bavail: space.available / BLOCK,
            f_namemax: 255,
            ..StatVfs::default()
        });
    }
    0
}

const OPERATIONS: Operations = Operations {
    getattr,
    readlink: None,
    mknod: None,
    mkdir,
    unlink,
    rmdir,
    symlink: None,
    rename,
    link: None,
    chmod,
    chown,
    truncate,
    open,
    read,
    write,
    statfs,
    flush,
    release,
    fsync,
    setxattr: None,
    getxattr: None,
    listxattr: None,
    removexattr: None,
    opendir: None,
    readdir,
    releasedir: None,
    fsyncdir: None,
    init,
    destroy: None,
    access: None,
    create,
    lock: None,
    utimens,
};

/// Ok when the loop ended normally (taken down, or a signal), else an errno.
pub fn serve(fs: &mut FsCore, fuse_fd: RawFd) -> Result<()> {
    let mut args = Args {
        argc: 0,
        argv: null_mut(),
        allocated: 0,
    };
    // "/dev/fd/N": libfuse serves the descriptor the session mounted, and mounts nothing itself.
    let mountpoint = CString::new(format!("/dev/fd/{fuse_fd}")).unwrap_or_default();
    // SAFETY: libfuse's calls in the order fuse.h gives, each on what the one before made. It copies the arguments and
    // the operations, and uses the file system only in the loop, which ends before `fs` is used here again.
    unsafe {
        if fuse_opt_add_arg(&mut args, c"thimsy-sharefs".as_ptr()) != 0 {
            return Err(ENOMEM);
        }
        let fs: *mut FsCore = fs;
        let f = fuse_new_31(&mut args, &OPERATIONS, size_of::<Operations>(), fs.cast());
        fuse_opt_free_args(&mut args);
        if f.is_null() {
            return Err(EIO);
        }
        if fuse_mount(f, mountpoint.as_ptr()) != 0 {
            fuse_destroy(f);
            return Err(EIO);
        }
        let session = fuse_get_session(f);
        let handlers = fuse_set_signal_handlers(session) == 0;
        let r = fuse_loop(f);
        if handlers {
            fuse_remove_signal_handlers(session);
        }
        fuse_unmount(f);
        fuse_destroy(f);
        if r < 0 { Err(-r) } else { Ok(()) }
    }
}
