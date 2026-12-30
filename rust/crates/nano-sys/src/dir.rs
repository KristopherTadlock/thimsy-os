// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Working inside a folder that is held open, so that what was checked is what is used: each call takes the folder and
//! a name in it. Names are bytes; one with a NUL inside is refused with EINVAL.

use std::ffi::{CStr, CString, c_char, c_int, c_long, c_uint, c_void};
use std::fs::{File, Metadata};
use std::io;
use std::os::fd::{AsRawFd, BorrowedFd, FromRawFd, IntoRawFd, OwnedFd, RawFd};
use std::ptr::NonNull;

pub const O_RDONLY: c_int = 0;
pub const O_WRONLY: c_int = 1;
pub const O_RDWR: c_int = 2;
pub const O_CREAT: c_int = 0o100;
pub const O_EXCL: c_int = 0o200;
pub const O_NOCTTY: c_int = 0o400;
pub const O_TRUNC: c_int = 0o1000;
pub const O_APPEND: c_int = 0o2000;
pub const O_NONBLOCK: c_int = 0o4000;
pub const O_CLOEXEC: c_int = 0o2000000;
/// Names a file without opening it.
pub const O_PATH: c_int = 0o10000000;
/// These three differ between the PC and the devices.
pub const O_NOFOLLOW: c_int = if ARM { 0o100000 } else { 0o400000 };
pub const O_DIRECTORY: c_int = if ARM { 0o40000 } else { 0o200000 };
const SYS_RENAMEAT2: c_long = if ARM { 276 } else { 316 };
const ARM: bool = cfg!(target_arch = "aarch64");

const AT_FDCWD: c_int = -100;
const AT_REMOVEDIR: c_int = 0x200;
const AT_SYMLINK_NOFOLLOW: c_int = 0x100;
const RENAME_NOREPLACE: c_uint = 1;
const RENAME_EXCHANGE: c_uint = 2;
const F_DUPFD_CLOEXEC: c_int = 1030;
const O_NAMES: c_int = O_RDONLY | O_DIRECTORY | O_CLOEXEC;

/// struct dirent, the same in glibc and in Android's C library on 64-bit. The record may be shorter than `name`.
#[repr(C)]
struct Dirent {
    d_ino: u64,
    d_off: i64,
    d_reclen: u16,
    d_type: u8,
    d_name: [c_char; 256],
}
same_in_c!(Dirent, dirent, d_ino, 0);
same_in_c!(Dirent, dirent, d_type, 18);
same_in_c!(Dirent, dirent, d_name, 19);

unsafe extern "C" {
    fn openat(dir: c_int, path: *const c_char, flags: c_int, ...) -> c_int;
    fn mkdirat(dir: c_int, path: *const c_char, mode: c_uint) -> c_int;
    fn unlinkat(dir: c_int, path: *const c_char, flags: c_int) -> c_int;
    fn renameat(from: c_int, old: *const c_char, to: c_int, new: *const c_char) -> c_int;
    fn linkat(
        from: c_int,
        old: *const c_char,
        to: c_int,
        new: *const c_char,
        flags: c_int,
    ) -> c_int;
    fn symlinkat(target: *const c_char, dir: c_int, path: *const c_char) -> c_int;
    fn readlinkat(dir: c_int, path: *const c_char, to: *mut c_char, size: usize) -> isize;
    fn fchownat(
        dir: c_int,
        path: *const c_char,
        user: c_uint,
        group: c_uint,
        flags: c_int,
    ) -> c_int;
    fn close(fd: c_int) -> c_int;
    fn fdopendir(fd: c_int) -> *mut c_void;
    fn readdir(dir: *mut c_void) -> *const Dirent;
    fn closedir(dir: *mut c_void) -> c_int;
    fn syscall(number: c_long, ...) -> c_long;
}

fn check(result: c_int) -> io::Result<()> {
    if result < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

fn c_name(name: &[u8]) -> io::Result<CString> {
    CString::new(name).map_err(|_| super::errno::error(super::errno::EINVAL))
}

fn open_at(dir: c_int, name: &[u8], flags: c_int, mode: u32) -> io::Result<OwnedFd> {
    let name = c_name(name)?;
    // SAFETY: the name ends with a NUL and outlives the call; the mode is what O_CREAT reads.
    let fd = unsafe { openat(dir, name.as_ptr(), flags | O_CLOEXEC, mode) };
    check(fd)?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

/// C's open, with exactly these flags and O_CLOEXEC.
pub fn open(path: &[u8], flags: c_int, mode: u32) -> io::Result<OwnedFd> {
    open_at(AT_FDCWD, path, flags, mode)
}

/// openat: `name` in `dir`.
pub fn open_in(dir: BorrowedFd, name: &[u8], flags: c_int, mode: u32) -> io::Result<OwnedFd> {
    open_at(dir.as_raw_fd(), name, flags, mode)
}

/// Closes a file and says whether that worked, which dropping it does not: a full disk or a network share can report a
/// failed write there first.
pub fn close_checked(file: impl Into<OwnedFd>) -> io::Result<()> {
    // SAFETY: into_raw_fd gives the descriptor up, so nothing closes or uses it after this.
    check(unsafe { close(file.into().into_raw_fd()) })
}

pub fn make_folder_in(dir: BorrowedFd, name: &[u8], mode: u32) -> io::Result<()> {
    let name = c_name(name)?;
    // SAFETY: the name ends with a NUL and outlives the call.
    check(unsafe { mkdirat(dir.as_raw_fd(), name.as_ptr(), mode) })
}

/// Removes a file or a link, never a folder.
pub fn remove_in(dir: BorrowedFd, name: &[u8]) -> io::Result<()> {
    let name = c_name(name)?;
    // SAFETY: the name ends with a NUL and outlives the call.
    check(unsafe { unlinkat(dir.as_raw_fd(), name.as_ptr(), 0) })
}

/// Removes an empty folder.
pub fn remove_folder_in(dir: BorrowedFd, name: &[u8]) -> io::Result<()> {
    let name = c_name(name)?;
    // SAFETY: the name ends with a NUL and outlives the call.
    check(unsafe { unlinkat(dir.as_raw_fd(), name.as_ptr(), AT_REMOVEDIR) })
}

pub fn rename_in(from: BorrowedFd, old: &[u8], to: BorrowedFd, new: &[u8]) -> io::Result<()> {
    let (old, new) = (c_name(old)?, c_name(new)?);
    // SAFETY: both names end with a NUL and outlive the call.
    check(unsafe { renameat(from.as_raw_fd(), old.as_ptr(), to.as_raw_fd(), new.as_ptr()) })
}

/// How [`rename_with`] treats what has the new name already.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Rename {
    /// EEXIST where something has the name.
    New,
    /// The two change places.
    Exchange,
}

/// renameat2, by its number: older C libraries of Android do not have the function. EINVAL where the file system
/// cannot do it (exFAT, FUSE).
pub fn rename_with(
    from: BorrowedFd,
    old: &[u8],
    to: BorrowedFd,
    new: &[u8],
    how: Rename,
) -> io::Result<()> {
    let (old, new) = (c_name(old)?, c_name(new)?);
    let flags = match how {
        Rename::New => RENAME_NOREPLACE,
        Rename::Exchange => RENAME_EXCHANGE,
    };
    // SAFETY: renameat2's arguments in its order; both names end with a NUL and outlive the call.
    let result = unsafe {
        syscall(
            SYS_RENAMEAT2,
            from.as_raw_fd(),
            old.as_ptr(),
            to.as_raw_fd(),
            new.as_ptr(),
            flags,
        )
    };
    if result < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

/// A second name for a file. A link is linked itself and not followed.
pub fn link_in(from: BorrowedFd, old: &[u8], to: BorrowedFd, new: &[u8]) -> io::Result<()> {
    let (old, new) = (c_name(old)?, c_name(new)?);
    // SAFETY: both names end with a NUL and outlive the call.
    check(unsafe {
        linkat(
            from.as_raw_fd(),
            old.as_ptr(),
            to.as_raw_fd(),
            new.as_ptr(),
            0,
        )
    })
}

pub fn make_link_in(target: &[u8], dir: BorrowedFd, name: &[u8]) -> io::Result<()> {
    let (target, name) = (c_name(target)?, c_name(name)?);
    // SAFETY: both end with a NUL and outlive the call.
    check(unsafe { symlinkat(target.as_ptr(), dir.as_raw_fd(), name.as_ptr()) })
}

/// Where a link leads. ENAMETOOLONG for 4096 bytes and more, which no path has.
pub fn read_link_in(dir: BorrowedFd, name: &[u8]) -> io::Result<Vec<u8>> {
    let name = c_name(name)?;
    let mut target = vec![0u8; 4096];
    // SAFETY: the name ends with a NUL; at most the buffer's length is written to it.
    let size = unsafe {
        readlinkat(
            dir.as_raw_fd(),
            name.as_ptr(),
            target.as_mut_ptr().cast(),
            target.len(),
        )
    };
    let size = usize::try_from(size).map_err(|_| io::Error::last_os_error())?;
    if size == target.len() {
        return Err(super::errno::error(super::errno::ENAMETOOLONG));
    }
    target.truncate(size);
    Ok(target)
}

/// Gives a file, a folder or a link itself (not what it leads to) to a user and a group.
pub fn give_in(dir: BorrowedFd, name: &[u8], user: u32, group: u32) -> io::Result<()> {
    let name = c_name(name)?;
    // SAFETY: the name ends with a NUL and outlives the call.
    check(unsafe {
        fchownat(
            dir.as_raw_fd(),
            name.as_ptr(),
            user,
            group,
            AT_SYMLINK_NOFOLLOW,
        )
    })
}

/// What a name is, where asking costs nothing: a file's own look at its metadata follows no link.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    File,
    Folder,
    Link,
    Other,
    /// The file system does not say; look at the file.
    Unknown,
}

struct Names(NonNull<c_void>);

impl Drop for Names {
    fn drop(&mut self) {
        // SAFETY: fdopendir's, closed once.
        unsafe { closedir(self.0.as_ptr()) };
    }
}

/// What a name is, whatever that is: a link itself and not what it leads to (fstatat with AT_SYMLINK_NOFOLLOW).
pub fn look_in(dir: BorrowedFd, name: &[u8]) -> io::Result<Metadata> {
    File::from(open_in(dir, name, O_PATH | O_NOFOLLOW, 0)?).metadata()
}

/// Calls `each` for every name in the folder but "." and "..", in the order the file system has them, until it answers
/// false. The folder may be one that was opened with O_PATH.
pub fn each_name(dir: BorrowedFd, each: impl FnMut(&[u8], Kind) -> bool) -> io::Result<()> {
    each_name_of(open_in(dir, b".", O_NAMES, 0)?, each)
}

/// As [`each_name`], through this descriptor itself, which was opened to read.
pub fn each_name_of(own: OwnedFd, mut each: impl FnMut(&[u8], Kind) -> bool) -> io::Result<()> {
    // SAFETY: a folder's descriptor that is this function's own.
    let names = NonNull::new(unsafe { fdopendir(own.as_raw_fd()) });
    let names = Names(names.ok_or_else(io::Error::last_os_error)?);
    // fdopendir took it: closedir closes it.
    let _ = own.into_raw_fd();
    loop {
        // "No more" and "failed" are the same answer; only errno tells them apart.
        set_errno(0);
        // SAFETY: the folder is open and only this thread reads it.
        let entry = unsafe { readdir(names.0.as_ptr()) };
        if entry.is_null() {
            let error = io::Error::last_os_error();
            return match error.raw_os_error() {
                Some(0) | None => Ok(()),
                Some(_) => Err(error),
            };
        }
        // SAFETY: a record that readdir filled, valid until its next call; the name ends with a NUL inside it. No
        // reference to the whole struct is made, as the record can be shorter.
        let (name, kind) = unsafe {
            (
                CStr::from_ptr((&raw const (*entry).d_name).cast()),
                (&raw const (*entry).d_type).read(),
            )
        };
        let name = name.to_bytes();
        if name == b"." || name == b".." {
            continue;
        }
        let kind = match kind {
            8 => Kind::File,
            4 => Kind::Folder,
            10 => Kind::Link,
            0 => Kind::Unknown,
            _ => Kind::Other,
        };
        if !each(name, kind) {
            return Ok(());
        }
    }
}

/// Leaves this number in errno, for the C++ that called.
pub fn set_errno(number: i32) {
    unsafe extern "C" {
        #[cfg_attr(target_os = "linux", link_name = "__errno_location")]
        #[cfg_attr(target_os = "android", link_name = "__errno")]
        fn errno_place() -> *mut c_int;
    }
    // SAFETY: this thread's own errno, always there.
    unsafe { *errno_place() = number };
}

/// syncfs: everything written to this file's file system is on the disk.
pub fn sync_file_system(file: BorrowedFd) -> io::Result<()> {
    unsafe extern "C" {
        fn syncfs(fd: c_int) -> c_int;
    }
    // SAFETY: no memory is passed.
    check(unsafe { syncfs(file.as_raw_fd()) })
}

/// A descriptor of this program's own for the file that `fd` has open, which stays its owner's: for one that C++ gives by
/// its number. EBADF when nothing is open under it.
pub fn same_as(fd: RawFd) -> io::Result<OwnedFd> {
    unsafe extern "C" {
        fn fcntl(fd: c_int, what: c_int, ...) -> c_int;
    }
    // SAFETY: no memory is passed. The answer is a new descriptor.
    let own = unsafe { fcntl(fd, F_DUPFD_CLOEXEC, 0 as c_int) };
    check(own)?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(own) })
}

/// The folder to hold and use names through.
pub fn hold(path: &[u8]) -> io::Result<OwnedFd> {
    open(path, O_PATH | O_DIRECTORY, 0)
}

/// Makes a folder's names durable: a rename or a removal in it is on the disk. The folder may be an O_PATH one.
pub fn sync_names(dir: BorrowedFd) -> io::Result<()> {
    File::from(open_in(dir, b".", O_NAMES, 0)?).sync_all()
}

#[cfg(test)]
mod tests {
    use super::super::errno;
    use super::*;
    use std::os::fd::AsFd;
    use std::os::unix::fs::MetadataExt;

    fn number(result: io::Result<()>) -> i32 {
        result.map_or_else(|e| errno::number(&e), |()| 0)
    }

    #[test]
    fn names_are_made_read_and_removed_in_a_folder_that_is_held() {
        let path = std::env::temp_dir().join(format!("nano-sys-dir-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&path);
        std::fs::create_dir(&path).unwrap();
        let held = hold(path.to_str().unwrap().as_bytes()).unwrap();
        let dir = held.as_fd();

        let made = open_in(dir, b"a", O_WRONLY | O_CREAT | O_EXCL, 0o600).unwrap();
        close_checked(made).unwrap();
        make_folder_in(dir, b"folder", 0o755).unwrap();
        make_link_in(b"a", dir, b"link").unwrap();
        link_in(dir, b"a", dir, b"b").unwrap();
        assert_eq!(std::fs::metadata(path.join("a")).unwrap().nlink(), 2);
        assert_eq!(read_link_in(dir, b"link").unwrap(), b"a");

        let mut names = Vec::new();
        each_name(dir, |name, kind| {
            names.push((name.to_vec(), kind));
            true
        })
        .unwrap();
        names.sort_by(|a, b| a.0.cmp(&b.0));
        let expected = [
            (b"a".to_vec(), Kind::File),
            (b"b".to_vec(), Kind::File),
            (b"folder".to_vec(), Kind::Folder),
            (b"link".to_vec(), Kind::Link),
        ];
        assert_eq!(names, expected);
        assert!(look_in(dir, b"link").unwrap().is_symlink());
        assert!(look_in(dir, b"folder").unwrap().is_dir());
        assert_eq!(look_in(dir, b"a").unwrap().nlink(), 2);
        assert_eq!(number(look_in(dir, b"no").map(drop)), errno::ENOENT);
        let mut asked = 0;
        each_name(dir, |_, _| {
            asked += 1;
            false
        })
        .unwrap();
        assert_eq!(asked, 1);

        assert_eq!(number(rename_in(dir, b"b", dir, b"c")), 0);
        let taken = rename_with(dir, b"c", dir, b"a", Rename::New);
        assert!([errno::EEXIST, errno::EINVAL].contains(&number(taken)));
        assert_eq!(number(remove_in(dir, b"folder")), errno::EISDIR);
        assert_eq!(number(remove_folder_in(dir, b"folder")), 0);
        assert_eq!(number(remove_in(dir, b"folder")), errno::ENOENT);
        assert_eq!(number(remove_in(dir, b"a\0b")), errno::EINVAL);
        assert_eq!(number(sync_names(dir)), 0);
        assert_eq!(
            errno::number(&open_in(dir, b"link", O_NOFOLLOW, 0).unwrap_err()),
            errno::ELOOP
        );
        std::fs::remove_dir_all(&path).unwrap();
    }

    #[test]
    fn a_descriptor_by_its_number_is_the_same_file() {
        let status = File::open("/proc/self/status").unwrap();
        let same = File::from(same_as(status.as_raw_fd()).unwrap());
        assert_ne!(same.as_raw_fd(), status.as_raw_fd());
        assert_eq!(
            same.metadata().unwrap().ino(),
            status.metadata().unwrap().ino()
        );
        assert!(same_as(-1).is_err());
    }

    #[test]
    fn errno_is_left_for_the_caller() {
        set_errno(errno::EXDEV);
        assert_eq!(
            io::Error::last_os_error().raw_os_error(),
            Some(errno::EXDEV)
        );
    }
}
