// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The kernel's side of thimsy-swap ([`SwapSys`]). Device mapper and the keyring are asked directly: the image has
//! neither dmsetup nor keyctl, and the key must not pass through another program's arguments.

use std::collections::HashSet;
use std::ffi::CStr;
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::mem::offset_of;
use std::os::fd::AsRawFd;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{FileExt, MetadataExt, OpenOptionsExt};

use thimsy_base::sys::{
    self, EBUSY, EEXIST, EINVAL, EIO, ENOENT, ENOSPC, O_DIRECTORY, O_NOFOLLOW, O_PATH, O_RDONLY,
};
use thimsy_base::{path, show};

use crate::calls::{self, DmIoctl, DmTargetSpec, code};
pub use crate::calls::{lock_memory, private_files};
use crate::sys::{DmInfo, DmTarget, EMEDIUMTYPE, ENXIO, Outcome, Space, SwapSys};
use crate::{RUN_DIR, cover};

const FOLDER: &CStr = c".thimsy-swap";
const FILE: &CStr = c"pages";
/// The cover's: one that nobody can write to, with room for nothing.
const COVER_OPTIONS: &CStr = c"size=4k,nr_inodes=4,mode=0555";
const ZRAM: &str = "/dev/zram0";
const ZRAM_C: &CStr = c"/dev/zram0";

#[derive(Default)]
pub struct Kernel {
    dm: Option<File>,
    drive: Option<File>,
    folder: Option<File>,
    file: Option<File>,
    held_loop: Option<File>,
    key: Option<i64>,
    /// the drive's
    device: u64,
}

impl Kernel {
    /// From here on SIGTERM and SIGINT only make [`SwapSys::stopped`] true.
    pub fn new() -> Self {
        calls::stop_on_signals();
        Self::default()
    }

    fn drive(&self) -> Outcome<&File> {
        self.drive.as_ref().ok_or(sys::EBADF)
    }

    fn file(&self) -> Outcome<&File> {
        self.file.as_ref().ok_or(sys::EBADF)
    }

    fn folder(&mut self) -> Outcome<&File> {
        if self.folder.is_none() {
            let flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
            self.folder = Some(calls::open_in(self.drive()?, FOLDER, flags, 0)?);
        }
        self.folder.as_ref().ok_or(sys::EBADF)
    }

    fn control(&mut self, call: std::ffi::c_ulong, request: &mut [u8]) -> Outcome {
        if self.dm.is_none() {
            self.dm = both_ways("/dev/mapper/control").ok();
        }
        // No device mapper, so no device either.
        calls::device_mapper(self.dm.as_ref().ok_or(ENXIO)?, call, request)
    }

    /// The drive's "major:minor".
    fn device_text(&self) -> String {
        let (major, minor) = major_minor(self.device);
        format!("{major}:{minor}")
    }

    /// The process has the folder, or something in it, as its working folder, its root or an open file.
    fn holds(&self, base: &str) -> bool {
        let here = |link: &std::path::Path| {
            let to = fs::read_link(link).unwrap_or_default();
            let name = FOLDER.to_bytes();
            // exFAT finds it in any case.
            let named = to
                .as_os_str()
                .as_bytes()
                .windows(name.len())
                .any(|w| w.eq_ignore_ascii_case(name));
            // The cover is another file system.
            named && fs::metadata(link).is_ok_and(|m| m.dev() == self.device)
        };
        let base = std::path::Path::new(base);
        let open = || {
            fs::read_dir(base.join("fd"))
                .into_iter()
                .flatten()
                .flatten()
        };
        here(&base.join("cwd")) || here(&base.join("root")) || open().any(|fd| here(&fd.path()))
    }
}

impl Drop for Kernel {
    fn drop(&mut self) {
        self.drop_key();
    }
}

fn both_ways(device: &str) -> Outcome<File> {
    OpenOptions::new()
        .read(true)
        .write(true)
        .open(device)
        .map_err(code)
}

fn loop_device(minor: u32) -> String {
    format!("/dev/loop{minor}")
}

/// glibc's major() and minor().
fn major_minor(device: u64) -> (u32, u32) {
    let major = (device >> 8 & 0xfff) | (device >> 32 & 0xffff_f000);
    let minor = (device & 0xff) | (device >> 12 & 0xffff_ff00);
    (major as u32, minor as u32)
}

// ---- Device mapper's requests ----

fn put(request: &mut [u8], place: usize, bytes: &[u8]) {
    request[place..place + bytes.len()].copy_from_slice(bytes);
}

fn number<const N: usize>(answer: &[u8], place: usize) -> Option<[u8; N]> {
    answer.get(place..place + N)?.try_into().ok()
}

fn u32_at(answer: &[u8], place: usize) -> Option<u32> {
    number(answer, place).map(u32::from_ne_bytes)
}

fn u64_at(answer: &[u8], place: usize) -> Option<u64> {
    number(answer, place).map(u64::from_ne_bytes)
}

/// C's text at the start of `bytes`.
fn text(bytes: &[u8]) -> String {
    show(bytes).into_owned()
}

/// The start of a request about the device NAME, whose own names are short.
fn request(name: &str, flags: u32) -> Vec<u8> {
    let mut b = vec![0; size_of::<DmIoctl>()];
    // The oldest interface: nothing newer is needed.
    put(
        &mut b,
        offset_of!(DmIoctl, version),
        &calls::DM_VERSION_MAJOR.to_ne_bytes(),
    );
    let size = size_of::<DmIoctl>() as u32;
    put(&mut b, offset_of!(DmIoctl, data_start), &size.to_ne_bytes());
    put(&mut b, offset_of!(DmIoctl, flags), &flags.to_ne_bytes());
    put(&mut b, offset_of!(DmIoctl, name), name.as_bytes());
    b
}

/// The request that loads a table: each line with its parameters, a NUL and what fills it up to 8 bytes.
fn load_request(name: &str, table: &[DmTarget]) -> Vec<u8> {
    let mut b = request(name, calls::DM_SECURE_DATA_FLAG);
    put(
        &mut b,
        offset_of!(DmIoctl, target_count),
        &(table.len() as u32).to_ne_bytes(),
    );
    for target in table {
        let params = (target.params.len() + 1).next_multiple_of(8);
        let mut line = vec![0; size_of::<DmTargetSpec>() + params];
        let next = line.len() as u32;
        put(
            &mut line,
            offset_of!(DmTargetSpec, sector_start),
            &target.start.to_ne_bytes(),
        );
        put(
            &mut line,
            offset_of!(DmTargetSpec, length),
            &target.length.to_ne_bytes(),
        );
        put(
            &mut line,
            offset_of!(DmTargetSpec, next),
            &next.to_ne_bytes(),
        );
        put(
            &mut line,
            offset_of!(DmTargetSpec, target_type),
            target.kind.as_bytes(),
        );
        put(
            &mut line,
            size_of::<DmTargetSpec>(),
            target.params.as_bytes(),
        );
        b.extend(line);
    }
    b
}

/// What the kernel answered of a device's table.
fn read_info(answer: &[u8]) -> Option<DmInfo> {
    let (major, minor) = major_minor(u64_at(answer, offset_of!(DmIoctl, dev))?);
    let start = u32_at(answer, offset_of!(DmIoctl, data_start))? as usize;
    let count = u32_at(answer, offset_of!(DmIoctl, target_count))?;
    let flags = u32_at(answer, offset_of!(DmIoctl, flags))?;
    let mut table = vec![];
    let mut at = start;
    for _ in 0..count {
        let Some(line) = answer
            .get(at..)
            .filter(|line| line.len() > size_of::<DmTargetSpec>())
        else {
            break;
        };
        let (spec, params) = line.split_at(size_of::<DmTargetSpec>());
        table.push(DmTarget {
            start: u64_at(spec, offset_of!(DmTargetSpec, sector_start))?,
            length: u64_at(spec, offset_of!(DmTargetSpec, length))?,
            kind: text(&spec[offset_of!(DmTargetSpec, target_type)..]),
            params: text(params),
        });
        // Counted from the first line, unlike in a request.
        at = start + u32_at(spec, offset_of!(DmTargetSpec, next))? as usize;
    }
    Some(DmInfo {
        major,
        minor,
        table,
        loaded: flags & calls::DM_INACTIVE_PRESENT_FLAG != 0,
    })
}

/// The first page of a swap area of so many bytes (struct swap_header_v1), as mkswap writes it but for the name.
fn swap_header(page_size: usize, bytes: i64) -> Vec<u8> {
    let mut page = vec![0; page_size];
    let last = (bytes / page_size as i64 - 1) as u32;
    // After the boot bits: its version and the last page.
    put(&mut page, 1024, &1u32.to_ne_bytes());
    put(&mut page, 1028, &last.to_ne_bytes());
    put(&mut page, page_size - 10, b"SWAPSPACE2");
    page
}

/// A file of this program's, whole or not at all under its name.
pub fn replace_file(name: &str, line: &[u8]) -> Outcome {
    let part = format!("{name}.new");
    let mut file = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(true)
        .mode(0o600)
        .custom_flags(O_NOFOLLOW)
        .open(&part)
        .map_err(code)?;
    if file.write(line).map_err(code)? != line.len() {
        return Err(ENOSPC);
    }
    drop(file);
    fs::rename(&part, name).map_err(code)
}

impl SwapSys for Kernel {
    fn read(&mut self, path: &str) -> Outcome<Vec<u8>> {
        // In as few reads as it takes: a list of mounts may change between two.
        let mut text = Vec::with_capacity(16 * 1024);
        File::open(path)
            .and_then(|mut file| file.read_to_end(&mut text))
            .map_err(code)?;
        Ok(text)
    }

    fn write(&mut self, path: &str, text: &str) -> Outcome {
        let mut file = OpenOptions::new().write(true).open(path).map_err(code)?;
        // One call: a sysfs file takes no parts.
        file.write(text.as_bytes()).map(drop).map_err(code)
    }

    // ---- Device mapper ----

    fn dm_create(&mut self, name: &str) -> Outcome {
        self.control(calls::DM_DEV_CREATE, &mut request(name, 0))
    }

    fn dm_load(&mut self, name: &str, table: &[DmTarget]) -> Outcome {
        self.control(calls::DM_TABLE_LOAD, &mut load_request(name, table))
    }

    fn dm_switch(&mut self, name: &str) -> Outcome {
        // No file system on it to be frozen.
        self.control(
            calls::DM_DEV_SUSPEND,
            &mut request(name, calls::DM_SKIP_LOCKFS_FLAG),
        )
    }

    fn dm_clear(&mut self, name: &str) -> Outcome {
        self.control(calls::DM_TABLE_CLEAR, &mut request(name, 0))
    }

    fn dm_remove(&mut self, name: &str) -> Outcome {
        self.control(calls::DM_DEV_REMOVE, &mut request(name, 0))
    }

    fn dm_info(&mut self, name: &str) -> Outcome<DmInfo> {
        let mut b = request(name, calls::DM_STATUS_TABLE_FLAG);
        b.resize(16384, 0);
        self.control(calls::DM_TABLE_STATUS, &mut b)?;
        read_info(&b).ok_or(EIO)
    }

    // ---- The key ----

    fn make_key(&mut self, description: &str, bytes: usize) -> Outcome {
        self.key = Some(calls::make_key(
            &calls::c_path(description.as_bytes())?,
            bytes,
        )?);
        Ok(())
    }

    fn drop_key(&mut self) {
        if let Some(key) = self.key.take() {
            calls::revoke_key(key);
        }
    }

    // ---- The games drive ----

    fn open_drive(&mut self, drive: &[u8]) -> Outcome {
        let at = OpenOptions::new()
            .read(true)
            .custom_flags(O_PATH | O_DIRECTORY | O_NOFOLLOW)
            .open(path(drive))
            .map_err(code)?;
        // A copy of the drive's mount without what is mounted on it: the cover stays on for all others.
        let tree = calls::copy_of_mount(&at)?;
        if calls::file_system(&tree)?.f_type != calls::EXFAT_SUPER_MAGIC {
            return Err(EMEDIUMTYPE);
        }
        self.device = tree.metadata().map_err(code)?.dev();
        self.drive = Some(tree);
        Ok(())
    }

    fn space(&mut self) -> Outcome<Space> {
        let s = calls::file_system(self.drive()?)?;
        // As statvfs: a file system need not say its unit twice.
        let unit = if s.f_frsize == 0 {
            s.f_bsize
        } else {
            s.f_frsize
        };
        let bytes = |blocks: u64| {
            i64::try_from(blocks)
                .unwrap_or(i64::MAX)
                .saturating_mul(unit)
        };
        Ok(Space {
            total: bytes(s.f_blocks),
            free: bytes(s.f_bavail),
        })
    }

    fn make_folder(&mut self) -> Outcome {
        let drive = self.drive()?;
        let there = calls::open_in(drive, FOLDER, O_PATH | O_NOFOLLOW, 0);
        if there.is_ok_and(|f| f.metadata().is_ok_and(|m| !m.is_dir())) {
            calls::remove_in(drive, FOLDER, 0)?;
        }
        match calls::make_folder_in(drive, FOLDER, 0o700) {
            Ok(()) | Err(EEXIST) => {}
            Err(e) => return Err(e),
        }
        calls::hide(self.folder()?);
        Ok(())
    }

    fn remove_folder(&mut self) -> Outcome {
        self.folder = None;
        calls::remove_in(self.drive()?, FOLDER, calls::AT_REMOVEDIR)
    }

    fn make_file(&mut self) -> Outcome {
        self.file = None;
        let flags = calls::O_RDWR | calls::O_CREAT | calls::O_EXCL | O_NOFOLLOW;
        let file = calls::open_in(self.folder()?, FILE, flags, 0o600)?;
        calls::hide(&file);
        self.file = Some(file);
        Ok(())
    }

    fn open_file(&mut self) -> Outcome {
        if self.file.is_none() {
            let flags = calls::O_RDWR | O_NOFOLLOW;
            self.file = Some(calls::open_in(self.folder()?, FILE, flags, 0)?);
        }
        Ok(())
    }

    /// exFAT writes which clusters are taken and how long the file is at different times. After a power cut between the
    /// two the clusters belong to no file, and fsck.exfat does not see it: the user would have lost that space. So
    /// every change of size is written through before anything else happens.
    fn reserve(&mut self, bytes: i64) -> Outcome {
        let file = self.file()?;
        if file.metadata().map_err(code)?.size() as i64 >= bytes {
            return Ok(());
        }
        match calls::allocate(file, bytes) {
            Ok(()) => file.sync_all().map_err(code),
            // Without fallocate exFAT takes the room as the file is made longer: it has no holes.
            Err(calls::EOPNOTSUPP | calls::ENOSYS) => self.cut(bytes),
            Err(e) => Err(e),
        }
    }

    fn cut(&mut self, bytes: i64) -> Outcome {
        let file = self.file()?;
        let bytes = u64::try_from(bytes).map_err(|_| EINVAL)?;
        file.set_len(bytes)
            .and_then(|()| file.sync_all())
            .map_err(code)
    }

    fn file_size(&mut self) -> Outcome<i64> {
        let file = calls::open_in(self.folder()?, FILE, O_PATH | O_NOFOLLOW, 0)?;
        let about = file.metadata().map_err(code)?;
        about.is_file().then_some(about.size() as i64).ok_or(ENOENT)
    }

    fn remove_file(&mut self) -> Outcome {
        self.file = None;
        match self.folder() {
            Err(ENOENT) => return Ok(()),
            Err(e) => return Err(e),
            Ok(_) => {}
        }
        // Its room first (see reserve). What cannot be cut is deleted all the same.
        if self.open_file().is_ok() {
            let _ = self.cut(0);
        }
        self.file = None;
        match calls::remove_in(self.folder()?, FILE, 0) {
            Err(ENOENT) => Ok(()),
            other => other,
        }
    }

    fn cover(&mut self, drive: &[u8]) -> Outcome {
        let mounts = self.read("/proc/self/mountinfo")?;
        if cover::uncovered_mount(&mounts, &self.device_text()).is_none() {
            return Ok(());
        }
        let at = OpenOptions::new()
            .read(true)
            .custom_flags(O_PATH | O_DIRECTORY | O_NOFOLLOW)
            .open(path(&cover::folder_of(drive)))
            .map_err(code)?;
        let at = format!("/proc/self/fd/{}", at.as_raw_fd());
        calls::mount_empty(&calls::c_path(at.as_bytes())?, COVER_OPTIONS)
    }

    fn uncover(&mut self, drive: &[u8]) -> Outcome {
        let at = calls::c_path(&cover::folder_of(drive))?;
        match calls::unmount(&at, calls::UMOUNT_NOFOLLOW) {
            // EINVAL: nothing is mounted there; ENOENT: no folder.
            Ok(()) | Err(EINVAL | ENOENT) => Ok(()),
            Err(_) => calls::unmount(&at, calls::UMOUNT_NOFOLLOW | calls::MNT_DETACH),
        }
    }

    fn covered(&mut self) -> Result<(), Vec<u8>> {
        let device = self.device_text();
        let have = self.folder().is_ok();
        let all =
            fs::read_dir("/proc").map_err(|e| format!("/proc: {}", sys::strerror(code(e))))?;
        let mut seen = HashSet::new();
        for process in all.flatten() {
            let pid = process
                .file_name()
                .to_str()
                .and_then(|name| name.parse::<u32>().ok());
            let Some(pid) = pid.filter(|pid| *pid != std::process::id()) else {
                continue;
            };
            let base = format!("/proc/{pid}");
            let Ok(namespace) = fs::read_link(format!("{base}/ns/mnt")) else {
                continue; // it ended, or a kernel thread
            };
            if seen.insert(namespace) {
                let mounts = self.read(&format!("{base}/mountinfo")).unwrap_or_default();
                if let Some(at) = cover::uncovered_mount(&mounts, &device) {
                    return Err([
                        format!("process {pid} has ").as_bytes(),
                        at,
                        b" without its cover",
                    ]
                    .concat());
                }
            }
            if have && self.holds(&base) {
                return Err(format!("process {pid} holds it open").into());
            }
        }
        Ok(())
    }

    // ---- The loop device ----

    fn loop_attach(&mut self) -> Outcome<u32> {
        let control = both_ways("/dev/loop-control")?;
        // Another program may take the free device between the two calls.
        for _ in 0..8 {
            let minor = calls::free_loop(&control)?;
            let device = both_ways(&loop_device(minor))?;
            match calls::loop_configure(&device, self.file()?) {
                Ok(()) => {
                    // Held until the room holds it, or it would go again at once.
                    self.held_loop = Some(device);
                    return Ok(minor);
                }
                Err(EBUSY) => {}
                Err(e) => return Err(e),
            }
        }
        Err(EBUSY)
    }

    fn loop_fit(&mut self, minor: u32) -> Outcome {
        calls::loop_fit(&both_ways(&loop_device(minor))?)
    }

    fn loop_let_go(&mut self) {
        self.held_loop = None;
    }

    fn loop_bound(&mut self, minor: u32) -> bool {
        File::open(loop_device(minor)).is_ok_and(|device| calls::loop_bound(&device))
    }

    // ---- The swap area ----

    fn swap_header(&mut self, bytes: i64) -> Outcome {
        let page = swap_header(calls::page_size(), bytes);
        let device = OpenOptions::new().write(true).open(ZRAM).map_err(code)?;
        if device.write_at(&page, 0).map_err(code)? != page.len() {
            return Err(EIO);
        }
        device.sync_all().map_err(code)
    }

    fn swap_on(&mut self) -> Outcome {
        calls::swap_on(ZRAM_C)
    }

    fn swap_off(&mut self) -> Outcome {
        calls::swap_off(ZRAM_C)
    }

    fn drop_header(&mut self) -> Outcome {
        let device = OpenOptions::new().write(true).open(ZRAM).map_err(code)?;
        calls::discard_start(&device, calls::page_size())
    }

    // ---- The note ----

    fn read_note(&mut self) -> Outcome<Vec<u8>> {
        self.read(&format!("{RUN_DIR}/state"))
    }

    fn write_note(&mut self, text: &[u8]) -> Outcome {
        replace_file(&format!("{RUN_DIR}/state"), text)
    }

    fn now_ms(&mut self) -> i64 {
        sys::monotonic_ms()
    }

    fn sleep_ms(&mut self, ms: i64) {
        calls::sleep_ms(ms);
    }

    fn stopped(&mut self) -> bool {
        calls::stopped()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    use std::os::unix::fs::symlink;
    use std::path::{Path, PathBuf};

    use thimsy_base::sys::{ELOOP, ENOTEMPTY};

    /// A folder of its own for each test, which goes with it.
    struct Folder(PathBuf);

    impl Folder {
        fn new(name: &str) -> Self {
            let path =
                std::env::temp_dir().join(format!("thimsy-swap-{name}-{}", std::process::id()));
            let _ = fs::remove_dir_all(&path);
            fs::create_dir(&path).expect("a folder for the test");
            Self(path)
        }

        /// One with this folder for its drive.
        fn kernel(&self) -> Kernel {
            let drive = File::open(&self.0).expect("the folder");
            let mut kernel = Kernel::default();
            kernel.device = drive.metadata().expect("about the folder").dev();
            kernel.drive = Some(drive);
            kernel
        }

        fn swap(&self) -> PathBuf {
            self.0.join(".thimsy-swap")
        }
    }

    impl Drop for Folder {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn length(path: &Path) -> Option<u64> {
        fs::symlink_metadata(path).ok().map(|m| m.len())
    }

    #[test]
    fn a_table_as_device_mapper_reads_it() {
        let line = |start, kind: &str, params: &str| DmTarget {
            start,
            length: 8,
            kind: kind.into(),
            params: params.into(),
        };
        let b = load_request(
            "thimsy-swap-room",
            &[line(0, "linear", "7:6 0"), line(8, "error", "12345678")],
        );
        assert_eq!(b.len(), 312 + 40 + 8 + 40 + 16); // each text's NUL counted, up to eight bytes
        assert_eq!(&b[..12], [4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
        assert_eq!(u32_at(&b, 16), Some(312));
        assert_eq!(u32_at(&b, 20), Some(2));
        assert_eq!(u32_at(&b, 28), Some(0x8000));
        assert_eq!(&b[48..65], b"thimsy-swap-room\0");
        assert_eq!((u64_at(&b, 312), u64_at(&b, 320)), (Some(0), Some(8)));
        assert_eq!(
            (u32_at(&b, 332), u32_at(&b, 360 + 20)),
            (Some(48), Some(56))
        );
        assert_eq!(&b[336..343], b"linear\0");
        assert_eq!(&b[352..360], b"7:6 0\0\0\0");
        assert_eq!(&b[400..], b"12345678\0\0\0\0\0\0\0\0");
    }

    /// An answer as the kernel gives it: "next" counts from the first line there.
    fn answer() -> Vec<u8> {
        let mut b = request("thimsy-swap-room", calls::DM_INACTIVE_PRESENT_FLAG);
        put(&mut b, 20, &2u32.to_ne_bytes());
        put(&mut b, 40, &(253u64 << 8 | 3).to_ne_bytes());
        for (start, next, kind, params) in [(0u64, 48u32, "linear", "7:6 0"), (8, 104, "error", "")]
        {
            let mut line = vec![0; 48];
            put(&mut line, 0, &start.to_ne_bytes());
            put(&mut line, 8, &8u64.to_ne_bytes());
            put(&mut line, 20, &next.to_ne_bytes());
            put(&mut line, 24, kind.as_bytes());
            put(&mut line, 40, params.as_bytes());
            b.extend(line);
        }
        b
    }

    #[test]
    fn a_table_that_device_mapper_gives_back() {
        let b = answer();
        let info = read_info(&b).expect("an answer");
        assert_eq!((info.major, info.minor, info.loaded), (253, 3, true));
        let lines: Vec<_> = info
            .table
            .iter()
            .map(|t| (t.start, &t.kind[..], &t.params[..]))
            .collect();
        assert_eq!(lines, [(0, "linear", "7:6 0"), (8, "error", "")]);
        // Cut short anywhere, it is a shorter table or none, never a panic.
        for length in 0..b.len() {
            let lines = read_info(&b[..length]).map(|info| info.table.len());
            assert_eq!(
                lines,
                (length >= 48).then_some(usize::from(length > 352) + usize::from(length > 400))
            );
        }
        let mut b = answer();
        put(&mut b, 16, &u32::MAX.to_ne_bytes());
        assert_eq!(read_info(&b).map(|info| info.table.len()), Some(0));
    }

    #[test]
    fn a_devices_two_numbers() {
        assert_eq!(major_minor(179 << 8 | 5), (179, 5));
        // makedev(0x12345678, 0x9abcdef0)
        assert_eq!(
            major_minor(0x1234_59ab_cde6_78f0),
            (0x1234_5678, 0x9abc_def0)
        );
    }

    #[test]
    fn a_swap_areas_header() {
        let page = swap_header(4096, 2 << 30);
        assert_eq!(page.len(), 4096);
        assert_eq!(
            (u32_at(&page, 1024), u32_at(&page, 1028)),
            (Some(1), Some((2 << 18) - 1))
        );
        assert_eq!(&page[4086..], b"SWAPSPACE2");
    }

    #[test]
    fn the_files_life() {
        let folder = Folder::new("life");
        let (mut k, pages) = (folder.kernel(), folder.swap().join("pages"));
        assert_eq!(k.file_size(), Err(ENOENT)); // no folder yet
        assert_eq!(k.remove_file(), Ok(()));
        assert_eq!(k.make_folder(), Ok(()));
        assert_eq!(k.file_size(), Err(ENOENT));
        assert_eq!(k.open_file(), Err(ENOENT));
        assert_eq!(k.make_file(), Ok(()));
        assert_eq!(k.make_file(), Err(EEXIST));
        assert_eq!(k.open_file(), Ok(()));
        assert_eq!(k.reserve(1 << 20), Ok(()));
        assert_eq!(length(&pages), Some(1 << 20));
        assert_eq!(k.reserve(4096), Ok(())); // it is that long already
        assert_eq!(k.file_size(), Ok(1 << 20));
        assert_eq!(k.cut(8192), Ok(()));
        assert_eq!(k.file_size(), Ok(8192));
        assert_eq!(k.remove_folder(), Err(ENOTEMPTY));
        assert_eq!(k.remove_file(), Ok(()));
        assert_eq!(length(&pages), None);
        assert_eq!(k.remove_file(), Ok(()));
        assert_eq!(k.remove_folder(), Ok(()));
        assert_eq!(length(&folder.swap()), None);
        assert_eq!(k.remove_folder(), Err(ENOENT));
    }

    /// The drive is the user's, and a game's: what lies under the two names is not followed.
    #[test]
    fn what_something_else_put_under_the_names() {
        let folder = Folder::new("names");
        let other = folder.0.join("other");
        fs::write(&other, "a save").expect("a file");
        symlink(&other, folder.swap()).expect("a link");
        let mut k = folder.kernel();
        assert_eq!(k.make_folder(), Ok(()));
        assert!(folder.swap().symlink_metadata().is_ok_and(|m| m.is_dir()));

        let pages = folder.swap().join("pages");
        symlink(&other, &pages).expect("a link");
        assert_eq!(k.file_size(), Err(ENOENT)); // no file
        assert_eq!(k.open_file(), Err(ELOOP));
        assert_eq!(k.make_file(), Err(EEXIST));
        assert_eq!(k.remove_file(), Ok(()));
        assert_eq!(length(&pages), None);
        assert_eq!(fs::read(&other).ok(), Some(b"a save".to_vec()));
    }

    #[test]
    fn a_program_that_holds_the_folder_is_found() {
        let folder = Folder::new("holds");
        let mut k = folder.kernel();
        assert_eq!(k.make_folder(), Ok(()));
        let sleeper = std::process::Command::new("sleep")
            .arg("60")
            .current_dir(folder.swap())
            .spawn();
        let mut sleeper = sleeper.expect("a program in the folder");
        let at_work = format!("/proc/{}", sleeper.id());
        let found = k.holds(&at_work);
        let said = k.covered();
        // A folder of that name on another drive is nobody's business.
        k.device = 0;
        let elsewhere = k.holds(&at_work);
        let _ = sleeper.kill();
        let _ = sleeper.wait();
        assert!(found && !elsewhere);
        assert!(said.is_err());
    }
}
