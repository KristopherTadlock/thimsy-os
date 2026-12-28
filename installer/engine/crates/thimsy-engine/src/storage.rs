//! Prepare storage (universal_installer.md 7.3): lay out a card's folders,
//! copy the pack-ins, sort the user's ROMs and BIOS onto it, and update an
//! existing card without ever formatting or deleting.
//!
//! This slice works on a mounted card root (the drive the app picked and
//! the OS mounted). Formatting a blank drive -- GPT, exFAT with a non-zero
//! serial, the capacity probe -- is the raw-disk half and lands with the
//! per-host drive enumeration; until then a new card is formatted by the
//! OS or by D60firstboot on the device, and this job lays it out.
//!
//! Telling the installer's files from the user's (open decision 14) is by
//! record: `.thimsy-installer.json` on the card lists every file this job
//! wrote with its sha256 and where it came from. Only a pack-in may
//! refresh, and only the installer's own unmodified copy; the user's
//! ROMs and BIOS never overwrite a differing file, a file that was
//! already there byte-identical is not adopted as the installer's, and
//! two sources claiming one destination in a run do not overwrite each
//! other. Nothing is deleted but this job's own leftovers: a temporary
//! named exactly `<destination>.tmp.<pid>` beside a file this run places,
//! left by a run that was stopped. Links on either side are never
//! followed: the card contract is regular files and folders only
//! (LIBRARY-FORMAT.md 1.1).
//!
//! A run can end at any point (the app's Stop, a pulled card, a power
//! cut), so the pack-ins about to be written are recorded first, as
//! `pending`: the next run credits to the installer exactly those that
//! landed, and they keep refreshing.

use crate::awake::Awake;
use crate::catalog::Catalog;
use crate::disk::FAT32_MAX_FILE;
use crate::error::EngineError;
use crate::{Code, Reporter};
use anyhow::{anyhow, bail, Context, Result};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

/// The record of what this job wrote, at the card root.
pub const RECORD: &str = ".thimsy-installer.json";

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Origin {
    Packin,
    User,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(untagged)]
enum RecordEntry {
    /// Version 1 records: a bare hash, origin unknown. Treated as the
    /// user's -- never refreshed -- since v1 also recorded files it had
    /// merely found identical.
    Bare(String),
    Full {
        sha256: String,
        origin: Origin,
        /// Fields a newer writer added to this entry, kept
        /// (LIBRARY-FORMAT.md 1.3, 4.28).
        #[serde(flatten)]
        extra: BTreeMap<String, serde_json::Value>,
    },
}

impl RecordEntry {
    fn sha256(&self) -> &str {
        match self {
            RecordEntry::Bare(h) => h,
            RecordEntry::Full { sha256, .. } => sha256,
        }
    }
    fn origin(&self) -> Origin {
        match self {
            RecordEntry::Bare(_) => Origin::User,
            RecordEntry::Full { origin, .. } => *origin,
        }
    }
}

#[derive(Debug, Serialize, Deserialize)]
struct Record {
    version: u32,
    /// Card-relative path (`/` separated) -> what was written there.
    #[serde(default)]
    files: BTreeMap<String, RecordEntry>,
    /// Pack-ins a run was about to write (path -> the source's sha256),
    /// on the card only while its copies are under way or after it was
    /// cut: [`resolve_pending`] settles them.
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pending: BTreeMap<String, String>,
    /// Fields a newer writer added, kept (LIBRARY-FORMAT.md 1.3).
    #[serde(flatten)]
    extra: BTreeMap<String, serde_json::Value>,
}
impl Default for Record {
    fn default() -> Self {
        Record {
            version: 2,
            files: BTreeMap::new(),
            pending: BTreeMap::new(),
            extra: BTreeMap::new(),
        }
    }
}

impl Record {
    fn validate(&self) -> Result<()> {
        if self.version == 0 || self.version > 2 {
            bail!(
                "{RECORD} is version {}, which this installer does not understand",
                self.version
            );
        }
        let files = self.files.iter().map(|(path, e)| (path, e.sha256()));
        let pending = self.pending.iter().map(|(path, h)| (path, h.as_str()));
        for (path, sha256) in files.chain(pending) {
            if !plain_rel(path)
                || sha256.len() != 64
                || !sha256.bytes().all(|b| b.is_ascii_hexdigit())
            {
                bail!("{RECORD} has a bad entry for {path:?}; refusing to guess from it");
            }
        }
        Ok(())
    }

    /// Records what was written at `rel`, keeping the fields a newer
    /// writer put in the entry it replaces.
    fn credit(&mut self, rel: &str, sha256: String, origin: Origin) {
        let extra = match self.files.remove(rel) {
            Some(RecordEntry::Full { extra, .. }) => extra,
            _ => BTreeMap::new(),
        };
        self.files.insert(
            rel.to_string(),
            RecordEntry::Full {
                sha256,
                origin,
                extra,
            },
        );
    }
}

#[derive(Debug, Default, Clone, Serialize)]
pub struct StorageReport {
    /// The root's identity token ([`root_id`]), reported on a preview
    /// so the real run can confirm it (`--confirm-root-id`) and refuse
    /// a different card mounted at the same path in between.
    pub root_id: Option<String>,
    pub folders_made: Vec<String>,
    pub copied: Vec<String>,
    /// Already there, byte-identical: left alone.
    pub kept_identical: Vec<String>,
    /// There, but different from what the installer wrote (or never wrote):
    /// the user's file, kept.
    pub kept_changed: Vec<String>,
    /// Not copied: the source could not be read, or writing it to the
    /// card failed (full, faulty or fake-capacity card), with a `warn` that
    /// says which. Whatever was at that path before is unchanged.
    pub failed: Vec<String>,
    /// ROMs that could not be placed (unknown or shared extension), and
    /// what was skipped in the source folders (links, non-regular files,
    /// unusable names, subfolders that cannot be read).
    pub unplaced: Vec<String>,
}

pub struct StorageOptions {
    /// The mounted card root.
    pub root: PathBuf,
    /// A pack-in tree as `thimsy-packins` ships it (`ROMs/`, `ES-DE/`).
    pub packins: Option<PathBuf>,
    /// The user's ROM folder to sort from.
    pub roms: Option<PathBuf>,
    /// The user's BIOS folder to copy from (into `bios/`, never shipped).
    pub bios: Option<PathBuf>,
    pub dry_run: bool,
    /// The root identity the preview reported ([`root_id`]); the real
    /// run repeats it and refuses a different root. `None` is not
    /// binding (a preview, or a direct caller); `Some("")` binds to a
    /// preview that could report no identity.
    pub confirm_root_id: Option<String>,
}

/// The best identity obtainable for a mounted root, as an opaque
/// token: on Unix the device and inode of the root folder plus, on
/// Linux, the mounted volume's UUID and partition UUID where udev
/// publishes them (`/dev/disk/by-uuid`, `by-partuuid` -- for FAT/exFAT
/// the UUID is the volume serial); on Windows the volume serial.
/// (`statfs` f_fsid is not that identity on Linux: FAT and exFAT set
/// it from the block device number, `huge_encode_dev(sb->s_bdev->bd_dev)`,
/// so two cards in the same reader share it, exactly like the device
/// number itself.) On macOS the volume's UUID is added the same way. A
/// Windows volume whose serial is 0 has no identity (`None`), which the
/// app tells the user. A different card mounted at the same path between
/// preview and Prepare changes the token where a volume identity is
/// obtainable; where none is (no udev links, no UUID), it binds the
/// device and root inode only and a same-reader swap may go undetected,
/// as with a drive serial the host does not report. Remounting the same card
/// may change it too, which only costs a fresh preview; cloned cards
/// with the same serial cannot be told apart by any of this.
pub fn root_id(root: &Path) -> Option<String> {
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt;
        let m = std::fs::metadata(root).ok()?;
        let mut id = format!("{}:{}", m.dev(), m.ino());
        #[cfg(target_os = "linux")]
        for volume in linux_volume_ids(root) {
            id.push(':');
            id.push_str(&volume);
        }
        #[cfg(target_os = "macos")]
        if let Some(uuid) = macos_volume_uuid(root) {
            id.push_str(":uuid=");
            id.push_str(&uuid);
        }
        Some(id)
    }
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        use windows_sys::Win32::Storage::FileSystem::{GetVolumeInformationW, GetVolumePathNameW};
        let wide: Vec<u16> = root.as_os_str().encode_wide().chain([0]).collect();
        let mut volume = [0u16; 1024];
        let mut serial: u32 = 0;
        // SAFETY: buffers are sized as passed; strings are NUL-terminated.
        unsafe {
            if GetVolumePathNameW(wide.as_ptr(), volume.as_mut_ptr(), volume.len() as u32) == 0 {
                return None;
            }
            if GetVolumeInformationW(
                volume.as_ptr(),
                std::ptr::null_mut(),
                0,
                &mut serial,
                std::ptr::null_mut(),
                std::ptr::null_mut(),
                std::ptr::null_mut(),
                0,
            ) == 0
            {
                return None;
            }
        }
        (serial != 0).then(|| format!("{serial:08x}"))
    }
    #[cfg(not(any(unix, windows)))]
    {
        let _ = root;
        None
    }
}

/// The UUID of the volume `root` is on, where its file system reports one.
/// Without it two cards in one reader look the same: they share the device
/// number, and the inode of a FAT or exFAT root is always the same.
#[cfg(target_os = "macos")]
fn macos_volume_uuid(root: &Path) -> Option<String> {
    use std::os::unix::ffi::OsStrExt;
    /// What `getattrlist` fills in: its own length, then the UUID.
    #[repr(C)]
    struct Answer {
        len: u32,
        uuid: [u8; 16],
    }
    let root = std::ffi::CString::new(root.as_os_str().as_bytes()).ok()?;
    let mut answer = Answer {
        len: 0,
        uuid: [0; 16],
    };
    // SAFETY: the zeroed structs are plain data, the answer is sized as
    // passed, and both paths are NUL-terminated. Volume attributes are
    // answered for the mount point only, hence the statfs.
    let rc = unsafe {
        let mut st: libc::statfs = std::mem::zeroed();
        if libc::statfs(root.as_ptr(), &mut st) != 0 {
            return None;
        }
        let mut want: libc::attrlist = std::mem::zeroed();
        want.bitmapcount = libc::ATTR_BIT_MAP_COUNT;
        want.volattr = libc::ATTR_VOL_INFO | libc::ATTR_VOL_UUID;
        libc::getattrlist(
            st.f_mntonname.as_ptr(),
            (&mut want as *mut libc::attrlist).cast(),
            (&mut answer as *mut Answer).cast(),
            std::mem::size_of::<Answer>(),
            0,
        )
    };
    let reported =
        rc == 0 && answer.len as usize == std::mem::size_of::<Answer>() && answer.uuid != [0; 16];
    reported.then(|| hex::encode(answer.uuid))
}

/// Unescapes a mountinfo field: space, tab, newline and backslash are
/// octal-escaped (`\040` and friends) so fields split on whitespace.
#[cfg(target_os = "linux")]
fn unescape_mountinfo(field: &str) -> String {
    let mut out = String::with_capacity(field.len());
    let mut chars = field.chars();
    while let Some(c) = chars.next() {
        if c == '\\' {
            let octal: String = chars.by_ref().take(3).collect();
            if octal.len() == 3 {
                if let Ok(n) = u32::from_str_radix(&octal, 8) {
                    if let Some(c) = char::from_u32(n) {
                        out.push(c);
                        continue;
                    }
                }
            }
            out.push('\\');
            out.push_str(&octal);
        } else {
            out.push(c);
        }
    }
    out
}

/// The (major, minor) of the filesystem mounted at or above `root` in
/// mountinfo text: the longest mountpoint that is a component-wise
/// prefix of `root`, the last such mount when several stack on one
/// mountpoint (the topmost is listed last).
#[cfg(target_os = "linux")]
fn mount_device_for_path(mountinfo: &str, root: &Path) -> Option<(u64, u64)> {
    let mut best: Option<(usize, (u64, u64))> = None;
    for line in mountinfo.lines() {
        // Single spaces only: the kernel escapes space, tab, newline and
        // backslash, but not a label's U+3000 or U+00A0.
        let mut fields = line.split(' ');
        let (Some(_id), Some(_parent), Some(dev), Some(_fsroot), Some(mountpoint)) = (
            fields.next(),
            fields.next(),
            fields.next(),
            fields.next(),
            fields.next(),
        ) else {
            continue;
        };
        let Some((major, minor)) = dev.split_once(':') else {
            continue;
        };
        let (Ok(major), Ok(minor)) = (major.parse::<u64>(), minor.parse::<u64>()) else {
            continue;
        };
        let mountpoint = PathBuf::from(unescape_mountinfo(mountpoint));
        if root.starts_with(&mountpoint) {
            let depth = mountpoint.components().count();
            if best.is_none_or(|(d, _)| depth >= d) {
                best = Some((depth, (major, minor)));
            }
        }
    }
    best.map(|(_, dev)| dev)
}

/// The mounted volume's UUID/PARTUUID tokens for `root`, from udev's
/// `/dev/disk/by-uuid` and `by-partuuid` links whose target is the
/// block device mountinfo names for the mount holding `root`. Empty
/// where udev publishes none (or the mount is not a block device):
/// reading the serial off the device itself would need read access
/// to the partition node, which a desktop user usually does not have.
#[cfg(target_os = "linux")]
fn linux_volume_ids(root: &Path) -> Vec<String> {
    use std::os::unix::fs::MetadataExt;
    let Ok(root) = std::fs::canonicalize(root) else {
        return Vec::new();
    };
    let Ok(mountinfo) = std::fs::read_to_string("/proc/self/mountinfo") else {
        return Vec::new();
    };
    let Some((major, minor)) = mount_device_for_path(&mountinfo, &root) else {
        return Vec::new();
    };
    if major == 0 {
        return Vec::new(); // anonymous device (tmpfs, overlay): no volume
    }
    // makedev(): the kernel's dev_t encoding.
    let dev = ((major & 0xfff) << 8)
        | (minor & 0xff)
        | ((minor & !0xff) << 12)
        | ((major & !0xfff) << 32);
    let mut ids = Vec::new();
    for (dir, label) in [
        ("/dev/disk/by-uuid", "uuid"),
        ("/dev/disk/by-partuuid", "partuuid"),
    ] {
        let Ok(entries) = std::fs::read_dir(dir) else {
            continue;
        };
        let mut names: Vec<String> = entries
            .flatten()
            .filter(|e| std::fs::metadata(e.path()).is_ok_and(|m| m.rdev() == dev))
            .map(|e| e.file_name().to_string_lossy().to_lowercase())
            .collect();
        names.sort();
        names.dedup();
        ids.extend(names.into_iter().map(|n| format!("{label}={n}")));
    }
    ids
}

/// The contract folders: every system in Nano's list (a card moves between
/// devices; open decision 12's all-systems side, recorded in DECISIONS).
pub fn layout_folders(cat: &Catalog) -> Vec<String> {
    let mut out = vec![
        "ES-DE".to_string(),
        "ES-DE/gamelists".to_string(),
        "ES-DE/downloaded_media".to_string(),
        "ROMs".to_string(),
        "emulator_config".to_string(),
        "bios".to_string(),
    ];
    for s in &cat.systems {
        out.push(format!("ROMs/{}", s.folder));
    }
    out
}

/// A name the card contract allows (LIBRARY-FORMAT.md 1.1): no path
/// separators of either flavour, no FAT-illegal characters, no trailing
/// dot or space, not a Windows device name.
pub(crate) fn plain_name(name: &str) -> bool {
    // Room for the temp suffix and the card's 255-unit name limit
    // (exFAT counts UTF-16 units: a CJK character is one, an emoji two).
    if name.is_empty()
        || name.encode_utf16().count() > 240
        || name == "."
        || name == ".."
        || name.ends_with(['.', ' '])
        || name.chars().any(|c| {
            matches!(c, '/' | '\\' | ':' | '*' | '?' | '"' | '<' | '>' | '|') || c.is_control()
        })
    {
        return false;
    }
    let stem = name
        .split('.')
        .next()
        .unwrap_or(name)
        .trim_end_matches([' ', '.'])
        .to_ascii_uppercase();
    !matches!(
        stem.as_str(),
        "CON"
            | "PRN"
            | "AUX"
            | "NUL"
            | "COM1"
            | "COM2"
            | "COM3"
            | "COM4"
            | "COM5"
            | "COM6"
            | "COM7"
            | "COM8"
            | "COM9"
            | "LPT1"
            | "LPT2"
            | "LPT3"
            | "LPT4"
            | "LPT5"
            | "LPT6"
            | "LPT7"
            | "LPT8"
            | "LPT9"
    )
}

fn plain_rel(rel: &str) -> bool {
    !rel.is_empty() && rel.split('/').all(plain_name)
}

/// What [`walk_files`] returns: (absolute, relative) pairs, and the
/// relative names it skipped.
type WalkedFiles = (Vec<(PathBuf, String)>, Vec<String>);

/// Folders an operating system keeps at a drive's root: not the user's
/// files, and usually not readable. Skipped like dot-names.
const SYSTEM_FOLDERS: [&str; 3] = ["System Volume Information", "$RECYCLE.BIN", "lost+found"];

/// Every regular file under `dir`, sorted, as (absolute, relative) pairs,
/// plus what was skipped. Symlinks are not followed: a link on a card or
/// in a user's folder must not pull the job outside it, and a skipped
/// link is reported, not silently dropped. Non-UTF8 names are reported
/// rather than mangled into a destination another file could claim. Only
/// the chosen folder itself must be readable: a subfolder that is not is
/// reported and the rest is still taken.
fn walk_files(dir: &Path, rep: &Reporter) -> Result<WalkedFiles> {
    // Relative path from components, never string surgery: a backslash in
    // a Unix name is a name character (and one plain_name rejects), not a
    // separator.
    let rel_of = |p: &Path| {
        p.strip_prefix(dir)
            .map(|r| {
                r.components()
                    .map(|c| c.as_os_str().to_string_lossy().into_owned())
                    .collect::<Vec<_>>()
                    .join("/")
            })
            .unwrap_or_default()
    };
    let mut out = Vec::new();
    let mut skipped = Vec::new();
    let mut stack = vec![dir.to_path_buf()];
    while let Some(d) = stack.pop() {
        let mut entries = Vec::new();
        let listed = std::fs::read_dir(&d).and_then(|listing| {
            for entry in listing {
                entries.push(entry?);
            }
            Ok(())
        });
        if let Err(e) = listed {
            if d == dir {
                return Err(e).with_context(|| format!("reading {}", d.display()));
            }
            // What was listed before the error is still taken.
            let rel = rel_of(&d);
            rep.warn(format!("{rel}: this folder could not be read: {e}"));
            skipped.push(rel);
        }
        entries.sort_by_key(|e| e.path());
        for e in entries {
            let rel = rel_of(&e.path());
            let name = e.file_name();
            let Some(name) = name.to_str() else {
                skipped.push(rel);
                continue;
            };
            // Dot-names are invisible to card readers (LIBRARY-FORMAT
            // 1.6); they are not copied and not noise in the report.
            if name.starts_with('.') || name == "Thumbs.db" {
                continue;
            }
            let ft = match e.file_type() {
                Ok(ft) => ft,
                Err(e) => {
                    rep.warn(format!("{rel}: {e}"));
                    skipped.push(rel);
                    continue;
                }
            };
            if ft.is_dir() {
                if !SYSTEM_FOLDERS.iter().any(|s| s.eq_ignore_ascii_case(name)) {
                    stack.push(e.path());
                }
            } else if ft.is_file() {
                // Every component must survive as a card name.
                if rel.split('/').all(|c| !c.is_empty()) && plain_rel(&rel) {
                    out.push((e.path(), rel));
                } else {
                    skipped.push(rel);
                }
            } else {
                skipped.push(rel);
            }
        }
    }
    out.sort_by(|a, b| a.1.cmp(&b.1));
    skipped.sort();
    Ok((out, skipped))
}

/// Whether any existing folder above `root/rel` is a link or no folder:
/// writing through it would leave the card.
fn parents_blocked(root: &Path, rel: &str) -> bool {
    let parts: Vec<&str> = rel.split('/').collect();
    let mut at = root.to_path_buf();
    for part in &parts[..parts.len() - 1] {
        at.push(part);
        match std::fs::symlink_metadata(&at) {
            Ok(m) if m.is_dir() => {}
            Ok(_) => return true,
            Err(_) => {} // missing: made later; deeper parts still checked
        }
    }
    false
}

/// [`parents_blocked`], or the destination itself is no regular file.
fn dest_blocked(root: &Path, rel: &str) -> bool {
    if parents_blocked(root, rel) {
        return true;
    }
    match std::fs::symlink_metadata(root.join(rel)) {
        Ok(m) => !m.is_file(),
        Err(_) => false,
    }
}

/// Writes `src` to a fresh temporary name beside `dest` (the contract's
/// `<name>.tmp.<pid>`, LIBRARY-FORMAT.md 1.2), fsyncs, reads back, and
/// renames over `dest`. The temporary is created exclusively, so a
/// pre-planted file or link at that name is never truncated, and it is
/// removed on every failure path.
fn copy_via_temp(src: &Path, dest: &Path, rel: &str, src_hash: &str, bar: &mut Bar) -> Result<()> {
    let parent = dest.parent().context("destination has no folder")?;
    std::fs::create_dir_all(parent)?;
    let base = dest
        .file_name()
        .context("destination has no name")?
        .to_string_lossy();
    let mut tmp = None;
    for n in 0..100 {
        let cand = parent.join(if n == 0 {
            format!("{base}.tmp.{}", std::process::id())
        } else {
            format!("{base}.tmp.{}-{n}", std::process::id())
        });
        match std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .create_new(true)
            .open(&cand)
        {
            Ok(f) => {
                tmp = Some((cand, f));
                break;
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(e.into()),
        }
    }
    let (tmp, mut to) = tmp.context("no free temporary name on the card")?;
    let result = (|| -> Result<()> {
        let mut from = std::fs::File::open(src)?;
        let size = from.metadata()?.len();
        bar.pass(2);
        #[cfg(target_os = "linux")]
        let out = &mut KeepUp {
            file: &to,
            step: 32 << 20,
            written: 0,
            sent: 0,
            stored: 0,
        };
        #[cfg(not(target_os = "linux"))]
        let out = &mut to;
        crate::util::copy_exact(&mut from, out, size, &mut |d| bar.moved(d, size))?;
        to.sync_all()?;
        // Read back from the card, not the page cache the copy just
        // filled: a fake-capacity card that drops writes would
        // otherwise hash-verify from cache (as in sdcard's verify,
        // whose fadvise is likewise checked: a failure is a verify
        // failure, never a pass from cache).
        #[cfg(target_os = "linux")]
        {
            use std::os::unix::io::AsRawFd;
            // SAFETY: `to` is the open temporary; fadvise only
            // drops its clean cached pages. It returns the error
            // number directly (0 on success), not -1/errno.
            let rc =
                unsafe { libc::posix_fadvise(to.as_raw_fd(), 0, 0, libc::POSIX_FADV_DONTNEED) };
            if rc != 0 {
                return Err(EngineError::new(
                    Code::VerifyFailed,
                    format!(
                        "{rel}: could not drop the card's cache before checking it: {}",
                        std::io::Error::from_raw_os_error(rc)
                    ),
                )
                .into());
            }
        }
        #[cfg(target_os = "macos")]
        {
            use std::os::unix::io::AsRawFd;
            // SAFETY: `to` is the open temporary; F_NOCACHE only sets
            // the cache policy for reads through it, as in sdcard's
            // verify. Checked: a failure is a verify failure.
            let rc = unsafe { libc::fcntl(to.as_raw_fd(), libc::F_NOCACHE, 1) };
            if rc != 0 {
                return Err(EngineError::new(
                    Code::VerifyFailed,
                    format!(
                        "{rel}: could not bypass the card's cache before checking it: {}",
                        std::io::Error::last_os_error()
                    ),
                )
                .into());
            }
        }
        // Read back through the same handle the cache was dropped
        // on (macOS F_NOCACHE is per-descriptor; reopening would
        // lose it), not by path.
        let len = to.metadata()?.len();
        bar.pass(1);
        #[cfg(not(windows))]
        let written = crate::util::sha256_range(&mut to, 0, len, &mut |d, t| bar.moved(d, t))?;
        drop(to);
        // Windows: reopened unbuffered, so the read-back comes from the
        // card, not the cache the copy just filled.
        #[cfg(windows)]
        let written = sha256_unbuffered(&tmp, len, &mut |d| bar.moved(d, len)).map_err(|e| {
            EngineError::new(
                Code::VerifyFailed,
                format!("{rel}: reading it back from the card: {e}"),
            )
        })?;
        if written != src_hash {
            return Err(EngineError::new(
                Code::VerifyFailed,
                format!("{rel} did not read back as written"),
            )
            .into());
        }
        std::fs::rename(&tmp, dest)?;
        #[cfg(unix)]
        if let Ok(d) = std::fs::File::open(parent) {
            let _ = d.sync_all();
        }
        Ok(())
    })();
    if result.is_err() {
        let _ = std::fs::remove_file(&tmp);
    }
    result
}

/// Writes a new file from its start, never far ahead of the card. Linux takes
/// gigabytes into memory much faster than a card stores them, and the bar,
/// which follows the writes, then stood still for minutes in the sync at the
/// end. Here each step is sent to the card while the next is written, so the
/// card is never idle and only about two steps are left for that sync, which
/// alone makes the file safe.
#[cfg(target_os = "linux")]
struct KeepUp<'a> {
    file: &'a std::fs::File,
    step: u64,
    /// The file's bytes so far; those sent to the card; those it has taken.
    written: u64,
    sent: u64,
    stored: u64,
}

#[cfg(target_os = "linux")]
impl KeepUp<'_> {
    fn keep_up(&mut self) -> std::io::Result<()> {
        if self.written - self.sent < self.step {
            return Ok(());
        }
        let send = libc::SYNC_FILE_RANGE_WRITE;
        let wait = libc::SYNC_FILE_RANGE_WAIT_BEFORE | send | libc::SYNC_FILE_RANGE_WAIT_AFTER;
        self.range(self.sent, self.written, send)?;
        self.range(self.stored, self.sent, wait)?;
        self.stored = self.sent;
        self.sent = self.written;
        Ok(())
    }

    fn range(&self, from: u64, to: u64, flags: libc::c_uint) -> std::io::Result<()> {
        use std::os::unix::io::AsRawFd;
        // A length of 0 would mean all of the file.
        if from == to {
            return Ok(());
        }
        let (at, len) = (from as libc::off64_t, (to - from) as libc::off64_t);
        // SAFETY: `file` is open; the call only writes out its cached pages.
        if unsafe { libc::sync_file_range(self.file.as_raw_fd(), at, len, flags) } == 0 {
            return Ok(());
        }
        let e = std::io::Error::last_os_error();
        match e.raw_os_error() {
            // Not offered here: the sync at the end does it all.
            Some(libc::ENOSYS | libc::EINVAL) => Ok(()),
            // A write that failed. The sync might not name it again.
            _ => Err(e),
        }
    }
}

#[cfg(target_os = "linux")]
impl std::io::Write for KeepUp<'_> {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        // Before the write: an error then never hides bytes that were taken.
        self.keep_up()?;
        let n = std::io::Write::write(&mut self.file, buf)?;
        self.written += n as u64;
        Ok(n)
    }

    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

/// The sha256 of the first `len` bytes of `path`, read with
/// FILE_FLAG_NO_BUFFERING: straight from the device, never from the
/// system cache (Windows' counterpart of the fadvise and F_NOCACHE above).
/// Unbuffered reads need a sector-aligned buffer, offset and size: the
/// buffer is aligned to 4 KiB (every sector size up to it) and read in
/// whole 1 MiB steps, so each offset stays aligned; the read at the end
/// of the file returns only what is left. A short read before the end
/// would leave the next offset unaligned, which fails (never a pass).
#[cfg(windows)]
fn sha256_unbuffered(
    path: &Path,
    len: u64,
    progress: &mut dyn FnMut(u64),
) -> std::io::Result<String> {
    use sha2::{Digest, Sha256};
    use std::io::Read;
    use std::os::windows::fs::OpenOptionsExt;
    const FILE_FLAG_NO_BUFFERING: u32 = 0x2000_0000;
    const FILE_FLAG_SEQUENTIAL_SCAN: u32 = 0x0800_0000;
    const STEP: usize = 1 << 20;
    const ALIGN: usize = 4096;
    let mut f = std::fs::OpenOptions::new()
        .read(true)
        .custom_flags(FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN)
        .open(path)?;
    let mut raw = vec![0u8; STEP + ALIGN];
    let at = raw.as_ptr().align_offset(ALIGN);
    let buf = &mut raw[at..at + STEP];
    let mut hasher = Sha256::new();
    let mut left = len;
    while left > 0 {
        let n = f.read(buf)?;
        if n == 0 {
            return Err(std::io::ErrorKind::UnexpectedEof.into());
        }
        let take = (n as u64).min(left) as usize;
        hasher.update(&buf[..take]);
        left -= take as u64;
        progress(len - left);
    }
    Ok(hasher
        .finalize()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect())
}

/// The temporaries stopped runs left beside the files this run places
/// (`planned`: each source and its card-relative destination) and beside the
/// record, as card-relative paths with their sizes. The run removes them
/// before its first copy, so their space is free for it: a game image cut
/// part way is gigabytes, and the next run has another pid, so nothing else
/// would ever free them. Only this job makes a file with a destination's own
/// name plus `.tmp.<pid>`; anything else, a folder or link of that name, a
/// planned destination and a recorded file are not listed.
fn stale_temps(root: &Path, planned: &[(&Path, String)], record: &Record) -> Vec<(String, u64)> {
    let mut folders: BTreeMap<&str, BTreeSet<String>> = BTreeMap::new();
    for rel in planned.iter().map(|(_, rel)| rel.as_str()).chain([RECORD]) {
        let (folder, name) = rel.rsplit_once('/').unwrap_or(("", rel));
        folders
            .entry(folder)
            .or_default()
            .insert(name.to_lowercase());
    }
    let keep: BTreeSet<String> = planned
        .iter()
        .map(|(_, rel)| rel)
        .chain(record.files.keys())
        .chain(record.pending.keys())
        .map(|rel| rel.to_lowercase())
        .collect();
    let mut stale = Vec::new();
    for (folder, names) in folders {
        let in_folder = |name: &str| match folder {
            "" => name.to_string(),
            _ => format!("{folder}/{name}"),
        };
        if parents_blocked(root, &in_folder("x")) {
            continue;
        }
        let Ok(entries) = std::fs::read_dir(root.join(folder)) else {
            continue;
        };
        for e in entries.flatten() {
            let name = e.file_name();
            let Some(name) = name.to_str() else {
                continue;
            };
            let ours = crate::util::strip_pid_tmp(name)
                .is_some_and(|base| names.contains(&base.to_lowercase()));
            let rel = in_folder(name);
            if !ours || keep.contains(&rel.to_lowercase()) {
                continue;
            }
            // The entry's own metadata: a link is not followed.
            if let Ok(m) = e.metadata() {
                if m.is_file() {
                    stale.push((rel, m.len()));
                }
            }
        }
    }
    stale
}

/// The bytes a run needs on the card at the least: the sources whose
/// destination is not there yet, each destination once. (A file that is
/// there is kept, or replaced by one of its own kind.) One too large for a
/// FAT32 card is left out: it is reported, not copied.
fn room_needed(root: &Path, planned: &[(&Path, String)], fat32: bool) -> u64 {
    let mut seen = BTreeSet::new();
    planned
        .iter()
        .filter(|(_, rel)| seen.insert(rel.to_lowercase()))
        .filter(|(_, rel)| {
            !dest_blocked(root, rel) && std::fs::symlink_metadata(root.join(rel)).is_err()
        })
        .filter_map(|(src, _)| std::fs::metadata(src).ok())
        .map(|m| m.len())
        .filter(|len| !fat32 || *len <= FAT32_MAX_FILE)
        .fold(0, u64::saturating_add)
}

/// Whether a pack-in tree's file belongs on a card: only its `ROMs/` and
/// `ES-DE/` trees do.
fn in_packin_layout(rel: &str) -> bool {
    rel.starts_with("ROMs/") || rel.starts_with("ES-DE/")
}

/// The pack-ins this run may write, for [`Record::pending`]: those whose
/// destination is free, or holds an earlier pack-in of ours. A destination
/// that holds a file we do not own is never listed, not even an identical
/// one, so it is not adopted later either.
fn pending_packins(
    root: &Path,
    files: &[(PathBuf, String)],
    hashes: &[Option<String>],
    record: &Record,
) -> BTreeMap<String, String> {
    let mut pending = BTreeMap::new();
    for ((_, rel), hash) in files.iter().zip(hashes) {
        let Some(hash) = hash else {
            continue; // unreadable: reported when its copy is tried
        };
        if !in_packin_layout(rel) || dest_blocked(root, rel) {
            continue;
        }
        let write = match record.files.get(rel) {
            Some(e) if e.origin() == Origin::Packin => e.sha256() != hash,
            _ => std::fs::symlink_metadata(root.join(rel)).is_err(),
        };
        if write {
            pending.insert(rel.clone(), hash.clone());
        }
    }
    pending
}

/// Settles what a cut run left in [`Record::pending`]: a path whose file
/// on the card has the hash the run was writing did land, and is the
/// installer's. Anything else keeps the entry it had. Judged by the card
/// alone, so a pack-in that changed again since still refreshes.
fn resolve_pending(root: &Path, record: &mut Record, rep: &Reporter) {
    for (rel, sha256) in std::mem::take(&mut record.pending) {
        let path = root.join(&rel);
        if dest_blocked(root, &rel) || !path.is_file() {
            continue;
        }
        match crate::util::sha256_file(&path, |_, _| {}) {
            Ok(on_card) if on_card == sha256 => record.credit(&rel, sha256, Origin::Packin),
            Ok(_) => {}
            Err(e) => rep.warn(format!("{rel}: {e:#}")),
        }
    }
}

/// The bytes of each file of a phase (0 when they can't be told), and of all.
fn sizes(files: &[(PathBuf, String)]) -> (Vec<u64>, u64) {
    let sizes: Vec<u64> = files
        .iter()
        .map(|(src, _)| std::fs::metadata(src).map_or(0, |m| m.len()))
        .collect();
    let all = sizes.iter().copied().fold(0, u64::saturating_add);
    (sizes, all)
}

/// The progress of one phase, in bytes of its files. A file is read, written
/// and read back, or less when it is on the card already: each pass over it
/// takes a share of its bytes, so that they are all counted only once it is
/// finished, and the bar moves all through a large one.
struct Bar<'a> {
    rep: &'a Reporter,
    total: u64,
    /// The current pass goes from here to there.
    from: u64,
    to: u64,
    /// The end of the current file.
    end: u64,
    shown: Option<u64>,
}

impl<'a> Bar<'a> {
    fn new(rep: &'a Reporter, total: u64) -> Self {
        let mut bar = Bar {
            rep,
            total,
            from: 0,
            to: 0,
            end: 0,
            shown: None,
        };
        bar.show(0);
        bar
    }

    /// The turn of a file of `len` bytes. The one before is done with,
    /// however it ended: copied, kept, failed or not placed.
    fn file(&mut self, len: u64) {
        self.from = self.end;
        self.to = self.end;
        self.end = self.end.saturating_add(len);
        self.show(self.from);
    }

    /// The next pass over the file, the first of `left` it still needs.
    fn pass(&mut self, left: u64) {
        self.from = self.to;
        self.to = self.from + (self.end - self.from) / left;
    }

    /// The pass is at byte `done` of its `of`.
    fn moved(&mut self, done: u64, of: u64) {
        // Of a file of terabytes, more than 64 bits; never more than the
        // share itself after the division.
        let part = u128::from(self.to - self.from) * u128::from(done.min(of));
        let part = part.checked_div(u128::from(of)).unwrap_or(0) as u64;
        self.show(self.from + part);
    }

    /// The last file is done with.
    fn finish(&mut self) {
        self.file(0);
    }

    fn show(&mut self, at: u64) {
        // Many empty files, say: the end is said once.
        if self.shown != Some(at) {
            self.shown = Some(at);
            self.rep.progress("Preparing storage", at, self.total);
        }
    }
}

/// The card a run copies to.
struct Card<'a> {
    root: &'a Path,
    /// It holds no file over [`FAT32_MAX_FILE`].
    fat32: bool,
    /// Fails once the card at `root` is not the one the run started on.
    same: &'a dyn Fn() -> Result<()>,
}

/// Copies one file onto the card under the record rules. `src_hash` is the
/// source's sha256 when the caller already has it. `claims` is
/// every destination already claimed in this run (case-folded: the card
/// is case-insensitive), so flattening collisions keep the first file
/// and report the rest instead of overwriting. An error is the card's
/// (another one, or none, is at its place): the run ends there.
#[allow(clippy::too_many_arguments)]
fn copy_recorded(
    card: &Card,
    src: &Path,
    src_hash: Option<String>,
    rel: &str,
    origin: Origin,
    record: &mut Record,
    claims: &mut BTreeMap<String, String>,
    dry_run: bool,
    bar: &mut Bar,
) -> Result<CopyOutcome> {
    let (root, rep) = (card.root, bar.rep);
    if rel == RECORD || !plain_rel(rel) || dest_blocked(root, rel) {
        return Ok(CopyOutcome::KeptChanged);
    }
    let dest = root.join(rel);
    // One file's failure (an unreadable source, a full card, a read-only
    // file) is reported, not fatal to the rest of the job, and holds no
    // claim: a later source for the same destination may still land.
    let failed = |e: anyhow::Error| {
        rep.warn(format!("{rel}: {e:#}"));
        CopyOutcome::Failed
    };
    // Said at once: the copy would write 4 GB, fail, and do it again on
    // every later run.
    if card.fat32 && std::fs::metadata(src).is_ok_and(|m| m.len() > FAT32_MAX_FILE) {
        return Ok(failed(anyhow!(
            "the card is formatted as FAT32, which can't hold files over 4 GB"
        )));
    }
    let src_hash = match src_hash {
        Some(hash) => hash,
        None => {
            // Then the file on the card is read, or the copy is written and
            // read back, or (a preview) nothing.
            bar.pass(match (dest.is_file(), dry_run) {
                (true, _) => 2,
                (false, false) => 3,
                (false, true) => 1,
            });
            match crate::util::sha256_file(src, |d, t| bar.moved(d, t)) {
                Ok(hash) => hash,
                Err(e) => return Ok(failed(e)),
            }
        }
    };
    if let Some(claimed) = claims.get(&rel.to_lowercase()) {
        return Ok(if *claimed == src_hash {
            CopyOutcome::Identical
        } else {
            CopyOutcome::KeptChanged
        });
    }
    claims.insert(rel.to_lowercase(), src_hash.clone());
    if dest.is_file() {
        // Only a pack-in may be written over what is there.
        let refresh = origin == Origin::Packin && !dry_run;
        bar.pass(if refresh { 3 } else { 1 });
        let cur = match crate::util::sha256_file(&dest, |d, t| bar.moved(d, t)) {
            Ok(cur) => cur,
            Err(e) => {
                claims.remove(&rel.to_lowercase());
                return Ok(failed(e));
            }
        };
        if cur == src_hash {
            // Already there: not adopted. But when the record already
            // credits this path to the pack-ins, heal its hash (the user
            // put this version there by hand), or no later pack-in would
            // refresh it.
            let ours = record.files.get(rel).map(RecordEntry::origin) == Some(Origin::Packin);
            if origin == Origin::Packin && ours {
                record.credit(rel, src_hash, origin);
            }
            return Ok(CopyOutcome::Identical);
        }
        // Refresh only our own unmodified pack-in.
        let ours = record
            .files
            .get(rel)
            .is_some_and(|e| e.origin() == Origin::Packin && e.sha256() == cur);
        if origin != Origin::Packin || !ours {
            // Nothing was written, so this source holds no claim: a
            // later source for the same destination is judged against
            // the card as it is, not reported identical to a file that
            // never landed. (A dry run keeps the claim: there the
            // card never changes, and the claim is what stops two
            // sources both reporting copied.)
            if !dry_run {
                claims.remove(&rel.to_lowercase());
            }
            return Ok(CopyOutcome::KeptChanged);
        }
    }
    if !dry_run {
        // Hashing a disc image takes minutes: look again before writing.
        (card.same)()?;
        if let Err(e) = copy_via_temp(src, &dest, rel, &src_hash, bar) {
            claims.remove(&rel.to_lowercase());
            return Ok(failed(e));
        }
    }
    record.credit(rel, src_hash, origin);
    Ok(CopyOutcome::Copied)
}

enum CopyOutcome {
    Copied,
    Identical,
    KeptChanged,
    Failed,
}

fn tally(report: &mut StorageReport, rel: String, outcome: CopyOutcome) {
    match outcome {
        CopyOutcome::Copied => report.copied.push(rel),
        CopyOutcome::Identical => report.kept_identical.push(rel),
        CopyOutcome::KeptChanged => report.kept_changed.push(rel),
        CopyOutcome::Failed => report.failed.push(rel),
    }
}

/// Extensions that belong to many systems whatever Nano's list says:
/// the list's `exts=` are intent filters for the systems that have
/// them, not a ROM-extension table (35 of 41 systems list none), so a
/// generic extension must never confidently place a file. Only a
/// distinctive extension listed for exactly one system places by
/// extension; the rest is reported. A real per-system extension source
/// is owed (DECISIONS CU-INST-LINUX-2).
const GENERIC_EXTS: [&str; 16] = [
    ".zip", ".7z", ".gz", ".bin", ".iso", ".cue", ".chd", ".img", ".mdf", ".cso", ".pbp", ".cdi",
    ".gdi", ".app", ".rom", ".dat",
];

/// Which system a ROM belongs to: its parent folder's name when that is
/// a system (case-insensitively, as the card is), else a distinctive
/// extension from Nano's list. `None` is reported, never guessed.
pub fn place_rom(cat: &Catalog, rel: &str) -> Option<String> {
    rom_place(cat, rel).map(|(system, _)| system)
}

/// Where a ROM goes on the card, `ROMs/<system>/...`. A ROM placed by a
/// system folder keeps every folder below that one: a multi-disc game's
/// folder (its discs and the .m3u that names them), a ScummVM or Sierra
/// game's folder (two games' RESOURCE.MAP must not meet). A ROM placed by
/// its extension alone goes in the system folder by its name.
pub fn rom_dest(cat: &Catalog, rel: &str) -> Option<String> {
    let (system, below) = rom_place(cat, rel)?;
    Some(format!("ROMs/{system}/{below}"))
}

/// Where a BIOS file goes on the card: the flat `bios/` drop folder.
fn bios_dest(rel: &str) -> String {
    format!("bios/{}", rel.rsplit('/').next().unwrap_or(rel))
}

/// The system and the path below the folder that placed it.
fn rom_place(cat: &Catalog, rel: &str) -> Option<(String, String)> {
    let parts: Vec<&str> = rel.split('/').collect();
    // The nearest ancestor folder that names a system wins, so
    // nes/sub/game.bin and scummvm/monkey/x.scummvm still place.
    let folders = &parts[..parts.len().saturating_sub(1)];
    for (i, parent) in folders.iter().enumerate().rev() {
        if let Some(s) = cat
            .systems
            .iter()
            .find(|s| s.folder.eq_ignore_ascii_case(parent))
        {
            return Some((s.folder.clone(), parts[i + 1..].join("/")));
        }
    }
    let name = parts.last().copied().unwrap_or(rel);
    let (stem, ext) = name.rsplit_once('.')?;
    if stem.is_empty() {
        return None;
    }
    let ext = format!(".{}", ext.to_ascii_lowercase());
    if GENERIC_EXTS.contains(&ext.as_str()) {
        return None;
    }
    let hits: Vec<&str> = cat
        .systems
        .iter()
        .filter(|s| s.extensions.iter().any(|e| e.eq_ignore_ascii_case(&ext)))
        .map(|s| s.folder.as_str())
        .collect();
    match hits.as_slice() {
        [only] => Some((only.to_string(), name.to_string())),
        _ => None,
    }
}

/// The record's text, read in one open (util::read_small_regular:
/// `O_NOFOLLOW | O_NONBLOCK`, regular file within the cap, never a
/// planted link or FIFO). `Ok(None)`: no record yet.
fn read_record_text(path: &Path) -> std::io::Result<Option<String>> {
    /// Far past any real record (an entry is ~150 bytes of JSON).
    const MAX_RECORD_BYTES: u64 = 64 * 1024 * 1024;
    match crate::util::read_small_regular(path, MAX_RECORD_BYTES)? {
        crate::util::SmallRead::Missing => Ok(None),
        crate::util::SmallRead::Text(text) => Ok(Some(text)),
        crate::util::SmallRead::NotRegular => Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "not a regular file",
        )),
        crate::util::SmallRead::TooLarge => Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "too large to be an installer record",
        )),
    }
}

fn load_record(root: &Path) -> Result<Record> {
    let path = root.join(RECORD);
    // An unreadable record is never overwritten (LIBRARY-FORMAT.md 1.2).
    let text = match read_record_text(&path) {
        Ok(Some(text)) => text,
        Ok(None) => return Ok(Record::default()),
        Err(e) if e.kind() == std::io::ErrorKind::InvalidData => {
            // The reader's own words: not a regular file, too large,
            // or not UTF-8 -- not all three are "not a regular file".
            bail!("{RECORD} on the card is unusable ({e}); refusing to write past it")
        }
        Err(e) => {
            return Err(e).context(format!("{RECORD} on the card cannot be read"));
        }
    };
    let mut record: Record = serde_json::from_str(&text)
        .with_context(|| format!("{RECORD} on the card does not parse"))?;
    record.validate()?;
    // A v1 record's entries are the user's, whatever a hand edit says:
    // only v2 records pack-in origin. Migrate on the next write.
    if record.version < 2 {
        for entry in record.files.values_mut() {
            if let RecordEntry::Full { origin, .. } = entry {
                *origin = Origin::User;
            }
        }
        record.version = 2;
    }
    // Hashes compare against sha256_file's lowercase hex; a hand-edited
    // record's upper-case hash (bare v1 entries included) must not read
    // as a different file.
    for entry in record.files.values_mut() {
        match entry {
            RecordEntry::Bare(sha256) | RecordEntry::Full { sha256, .. } => {
                *sha256 = sha256.to_lowercase();
            }
        }
    }
    for sha256 in record.pending.values_mut() {
        *sha256 = sha256.to_lowercase();
    }
    Ok(record)
}

fn write_record(root: &Path, record: &Record) -> Result<()> {
    let text = serde_json::to_string_pretty(record)?;
    crate::util::write_atomic(&root.join(RECORD), text.as_bytes())
        .with_context(|| format!("writing {RECORD} on the card"))
}

/// This computer's own places, canonical: the system root (`/`, or on
/// Windows the system drive's, `%SystemDrive%\`), the user's home folder,
/// and on macOS the system disk's data volume, which has a mount point of
/// its own. `None`: Windows does not say which drive is the system's.
fn system_places() -> Option<Vec<PathBuf>> {
    #[cfg(windows)]
    let (root, home) = {
        let mut root = PathBuf::from(std::env::var_os("SystemDrive")?);
        root.push("\\");
        (std::fs::canonicalize(root).ok()?, "USERPROFILE")
    };
    #[cfg(not(windows))]
    let (root, home) = (PathBuf::from("/"), "HOME");
    let mut places = vec![root];
    places.extend(std::env::var_os(home).and_then(|h| std::fs::canonicalize(h).ok()));
    #[cfg(target_os = "macos")]
    places.push(PathBuf::from("/System/Volumes/Data"));
    Some(places)
}

/// Whether a canonical card root may be prepared: not one of the system's
/// places, nor a folder that holds one (`/home`, `C:\Users`), and nothing
/// where those are not known. A drive root such as `E:\` is a card on
/// Windows (its `parent()` is None, so that is no test for "/").
fn root_allowed(canon_root: &Path, system: Option<&[PathBuf]>) -> bool {
    system.is_some_and(|places| !places.iter().any(|p| p.starts_with(canon_root)))
}

/// Keeps two runs off one card, or fails with `busy` while another run has
/// it: each would take the other's temporary copies for a stopped run's
/// leftovers, and the last to end would write its own record over the
/// other's. The lock is on an empty file in this computer's temporary
/// folder, named after the card (nothing is added to the card itself, and a
/// lock there may not work), and ends with the engine, however that ends.
/// `None`: it can't be had here (the file is another user's, say). That is
/// no reason to keep the user from the card: the run goes on without.
fn lock_card(root: &Path, id: Option<&str>, rep: &Reporter) -> Result<Option<std::fs::File>> {
    let card = match id {
        // Device and inode: the card, whatever path it was given by.
        Some(id) if cfg!(unix) => id.to_string(),
        // A Windows volume's serial says nothing about the folder, and may
        // not be there.
        id => format!(
            "{} {}",
            id.unwrap_or_default(),
            std::fs::canonicalize(root)?.display()
        ),
    };
    let name = format!(
        "thimsy-storage-{}.lock",
        &crate::util::sha256_hex(card.as_bytes())[..16]
    );
    match crate::job::lock_file(&std::env::temp_dir().join(name)) {
        Ok(Some(file)) => Ok(Some(file)),
        Ok(None) => Err(EngineError::new(
            Code::Busy,
            format!(
                "another Thimsy Installer task is preparing {}",
                root.display()
            ),
        )
        .hint("Another Thimsy Installer task is still copying to this card. Wait for it to finish, then try again.")
        .into()),
        Err(e) => {
            rep.info(format!(
                "couldn't make sure that no other run uses this card ({e:#}); going on"
            ));
            Ok(None)
        }
    }
}

/// Asked before each file (the one being copied is finished): a run whose
/// app is gone would keep the card from the next one, for hours with a large
/// ROM folder. That one goes on from where this stopped.
fn app_still_there() -> Result<()> {
    crate::tools::app_still_there("stopped before the next file")
}

/// Runs the Prepare-storage job on a mounted card root.
pub fn prepare(cat: &Catalog, opts: &StorageOptions, rep: &Reporter) -> Result<StorageReport> {
    let places = system_places();
    let allowed =
        std::fs::canonicalize(&opts.root).is_ok_and(|c| root_allowed(&c, places.as_deref()));
    if !opts.root.is_dir() || !allowed {
        return Err(EngineError::new(
            Code::BadInput,
            format!("{} is not a mounted card or drive", opts.root.display()),
        )
        .into());
    }
    if cat.systems.is_empty() {
        return Err(EngineError::new(
            Code::BadInput,
            "the catalog lists no systems; refusing to lay out a card from it",
        )
        .into());
    }
    // The preview binding: a real run repeats the identity the
    // preview reported, so a different card mounted at the same path
    // in between is refused before anything is written to it. Checked
    // again after the inputs are walked (below), just before the
    // first write: walking a large ROM folder is time enough to swap
    // the card at the same path.
    let check_root_id = |opts: &StorageOptions| -> Result<Option<String>> {
        let id = root_id(&opts.root);
        if let Some(confirm) = &opts.confirm_root_id {
            let ok = if confirm.is_empty() {
                id.is_none()
            } else {
                id.as_deref() == Some(confirm.as_str())
            };
            if !ok {
                return Err(EngineError::new(
                    Code::DriveChanged,
                    "that is not the card that was previewed; preview it again \
                     before preparing storage",
                )
                .into());
            }
        }
        Ok(id)
    };
    let root_id = check_root_id(opts)?;
    // Before the record and the card's files are read. A preview changes
    // nothing, and needs no lock.
    let _lock = if opts.dry_run {
        None
    } else {
        lock_card(&opts.root, root_id.as_deref(), rep)?
    };
    // And before each file: a card unmounted mid-run leaves its empty mount
    // folder, where the rest would land on this computer's own disk. In a
    // preview too: its report and its `root_id` are of one card.
    let started_on = root_id.clone();
    let same_card = || -> Result<()> {
        if check_root_id(opts)? != started_on || !opts.root.is_dir() {
            return Err(EngineError::new(
                Code::DriveChanged,
                "the card was taken out or changed while storage was being prepared",
            )
            .into());
        }
        Ok(())
    };
    // Validate and walk every input before anything on the card changes:
    // a wrong folder must fail with the card untouched.
    let root_canon = std::fs::canonicalize(&opts.root)?;
    let mut walked = Vec::new();
    for (label, dir) in [
        ("pack-ins", &opts.packins),
        ("ROMs", &opts.roms),
        ("BIOS", &opts.bios),
    ] {
        if let Some(dir) = dir {
            if !dir.is_dir() {
                return Err(EngineError::new(
                    Code::BadInput,
                    format!("the {label} folder {} cannot be read", dir.display()),
                )
                .into());
            }
            let canon = std::fs::canonicalize(dir)?;
            if canon == root_canon
                || canon.starts_with(&root_canon)
                || root_canon.starts_with(&canon)
            {
                return Err(EngineError::new(
                    Code::BadInput,
                    format!("the {label} folder is the card itself or inside it"),
                )
                .into());
            }
            walked.push(Some(walk_files(dir, rep)?));
        } else {
            walked.push(None);
        }
    }
    let [packins, roms, bios] = <[Option<_>; 3]>::try_from(walked).unwrap();
    if let Some((files, _)) = &packins {
        if !files.iter().any(|(_, rel)| in_packin_layout(rel)) {
            return Err(EngineError::new(
                Code::BadInput,
                "that pack-in folder holds no ROMs/ or ES-DE/ tree; nothing was written",
            )
            .into());
        }
    }
    // A record that can't be used is something the user can act on.
    let record = load_record(&opts.root);
    let mut record = record.map_err(|e| EngineError::new(Code::BadInput, format!("{e:#}")))?;
    // Every file this run places: its source and where it goes.
    let planned: Vec<(&Path, String)> = {
        let packins = packins.iter().flat_map(|(files, _)| files);
        let roms = roms.iter().flat_map(|(files, _)| files);
        let bios = bios.iter().flat_map(|(files, _)| files);
        packins
            .filter(|(_, rel)| in_packin_layout(rel))
            .map(|(src, rel)| (src.as_path(), rel.clone()))
            .chain(roms.filter_map(|(src, rel)| Some((src.as_path(), rom_dest(cat, rel)?))))
            .chain(bios.map(|(src, rel)| (src.as_path(), bios_dest(rel))))
            .collect()
    };
    let leftovers = stale_temps(&opts.root, &planned, &record);
    // What cannot fit is refused in the preview, not found out hours into
    // the copy. Where the free space is not known this says nothing: a copy
    // that finds the card full is `failed` and changes nothing.
    let space = crate::disk::probe(&opts.root).ok();
    let fat32 = space.is_some_and(|p| p.fat32);
    if let Some(space) = space {
        let need = room_needed(&opts.root, &planned, fat32);
        let free = leftovers
            .iter()
            .fold(space.free, |sum, (_, len)| sum.saturating_add(*len));
        if need > free {
            return Err(EngineError::new(
                Code::NotEnoughSpace,
                format!(
                    "the files need {} on the card; only {} is free",
                    crate::util::human_bytes(need),
                    crate::util::human_bytes(free)
                ),
            )
            .into());
        }
    }
    // The binding again, with the walk behind us and the first write
    // ahead: the card at this path must still be the previewed one.
    same_card()?;
    let mut report = StorageReport {
        root_id,
        ..StorageReport::default()
    };
    let mut claims: BTreeMap<String, String> = BTreeMap::new();
    let mut written = serde_json::to_string(&record).unwrap_or_default();
    // What a cut run was writing, settled from the card (in memory only on
    // a dry run, so the preview shows what the real run will do).
    resolve_pending(&opts.root, &mut record, rep);
    let flush = |record: &Record, written: &mut String| -> Result<()> {
        if opts.dry_run {
            return Ok(());
        }
        let text = serde_json::to_string(record).unwrap_or_default();
        if text != *written {
            same_card()?;
            write_record(&opts.root, record)?;
            *written = text;
        }
        Ok(())
    };

    let card = Card {
        root: &opts.root,
        fat32,
        same: &same_card,
    };

    // Up to the last record write, at the end. A preview writes nothing.
    let _awake = (!opts.dry_run).then(|| Awake::hold("Preparing storage", rep));
    let run = (|| -> Result<()> {
        rep.stage("storage_layout", "Preparing storage");
        same_card()?;
        let mut blocked: Vec<String> = Vec::new();
        for folder in layout_folders(cat) {
            let p = opts.root.join(&folder);
            let parent_blocked = blocked.iter().any(|b| folder.starts_with(&format!("{b}/")));
            if parent_blocked {
                report.kept_changed.push(folder);
                continue;
            }
            match std::fs::symlink_metadata(&p) {
                Ok(m) if m.is_dir() => {}
                Ok(_) => {
                    // A file or link where a contract folder goes: kept,
                    // reported, and nothing is written through it.
                    blocked.push(folder.clone());
                    report.kept_changed.push(folder);
                }
                Err(_) => {
                    if !opts.dry_run {
                        std::fs::create_dir_all(&p)
                            .with_context(|| format!("making {folder} on the card"))?;
                    }
                    report.folders_made.push(folder);
                }
            }
        }

        if !opts.dry_run {
            for (rel, _) in &leftovers {
                if let Err(e) = std::fs::remove_file(opts.root.join(rel)) {
                    rep.warn(format!(
                        "{rel}: a stopped run's leftover could not be removed: {e}"
                    ));
                }
            }
        }

        if let Some((files, skipped)) = &packins {
            rep.stage("storage_copy", "Preparing storage");
            report.unplaced.extend(skipped.iter().cloned());
            let (sizes, bytes) = sizes(files);
            // A real run goes over them twice: to read them all, then to
            // copy them.
            let rounds = if opts.dry_run { 1 } else { 2 };
            let mut bar = Bar::new(rep, bytes.saturating_mul(rounds));
            // The intent first, in one record write for the whole phase:
            // see Record::pending.
            let mut hashes: Vec<Option<String>> = vec![None; files.len()];
            if !opts.dry_run {
                for (((src, rel), hash), len) in files.iter().zip(&mut hashes).zip(&sizes) {
                    bar.file(*len);
                    app_still_there()?;
                    if in_packin_layout(rel) {
                        bar.pass(1);
                        *hash = crate::util::sha256_file(src, |d, t| bar.moved(d, t)).ok();
                    }
                }
                record.pending = pending_packins(&opts.root, files, &hashes, &record);
                flush(&record, &mut written)?;
            }
            for (((src, rel), hash), len) in files.iter().zip(hashes).zip(&sizes) {
                bar.file(*len);
                app_still_there()?;
                // Only the pack-in layout crosses: ROMs/ and ES-DE/.
                // Anything else is reported, not silently dropped.
                if !in_packin_layout(rel) {
                    report.unplaced.push(rel.clone());
                    continue;
                }
                same_card()?;
                let outcome = copy_recorded(
                    &card,
                    src,
                    hash,
                    rel,
                    Origin::Packin,
                    &mut record,
                    &mut claims,
                    opts.dry_run,
                    &mut bar,
                )?;
                tally(&mut report, rel.clone(), outcome);
            }
            bar.finish();
            // Every copy is in `files` now.
            record.pending.clear();
            flush(&record, &mut written)?;
        }

        if let Some((files, skipped)) = &roms {
            rep.stage("storage_copy", "Preparing storage");
            report.unplaced.extend(skipped.iter().cloned());
            let (sizes, bytes) = sizes(files);
            let mut bar = Bar::new(rep, bytes);
            for ((src, rel), len) in files.iter().zip(&sizes) {
                bar.file(*len);
                app_still_there()?;
                match rom_dest(cat, rel) {
                    Some(dest_rel) => {
                        same_card()?;
                        let outcome = copy_recorded(
                            &card,
                            src,
                            None,
                            &dest_rel,
                            Origin::User,
                            &mut record,
                            &mut claims,
                            opts.dry_run,
                            &mut bar,
                        )?;
                        tally(&mut report, dest_rel, outcome);
                    }
                    None => report.unplaced.push(rel.clone()),
                }
            }
            bar.finish();
            flush(&record, &mut written)?;
        }

        if let Some((files, skipped)) = &bios {
            rep.stage("storage_copy", "Preparing storage");
            report.unplaced.extend(skipped.iter().cloned());
            let (sizes, bytes) = sizes(files);
            let mut bar = Bar::new(rep, bytes);
            for ((src, rel), len) in files.iter().zip(&sizes) {
                bar.file(*len);
                app_still_there()?;
                let dest_rel = bios_dest(rel);
                same_card()?;
                let outcome = copy_recorded(
                    &card,
                    src,
                    None,
                    &dest_rel,
                    Origin::User,
                    &mut record,
                    &mut claims,
                    opts.dry_run,
                    &mut bar,
                )?;
                tally(&mut report, dest_rel, outcome);
            }
            bar.finish();
            flush(&record, &mut written)?;
        }
        Ok(())
    })();
    // Whatever was copied before a failure is still recorded, so a
    // refreshed pack-in is not wedged as "user changed" forever. (A run
    // that is killed never gets here: Record::pending covers that.)
    record.pending.clear();
    let flushed = flush(&record, &mut written);
    run?;
    flushed?;
    if !opts.dry_run && !opts.root.join(RECORD).exists() {
        same_card()?;
        write_record(&opts.root, &record)?;
    }
    Ok(report)
}

// Kept last: `dev i18n-strings` stops reading a file at its first test-only
// item.

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture() -> (tempfile::TempDir, Catalog) {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        (d, Catalog::bundled().unwrap())
    }

    fn opts(root: &Path) -> StorageOptions {
        StorageOptions {
            root: root.to_path_buf(),
            packins: None,
            roms: None,
            bios: None,
            dry_run: false,
            confirm_root_id: None,
        }
    }

    fn reporter() -> Reporter {
        Reporter::new(std::sync::Arc::new(crate::events::MemorySink::default()))
    }

    #[test]
    fn layout_makes_every_system_folder_and_never_deletes() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(root.join("ROMs/nes")).unwrap();
        std::fs::write(root.join("ROMs/nes/mine.nes"), b"game").unwrap();
        let rep = reporter();
        let r = prepare(&cat, &opts(&root), &rep).unwrap();
        assert!(root.join("ES-DE/gamelists").is_dir());
        assert!(root.join("emulator_config").is_dir());
        assert!(root.join("bios").is_dir());
        for s in &cat.systems {
            assert!(root.join("ROMs").join(&s.folder).is_dir(), "{}", s.folder);
        }
        assert_eq!(
            std::fs::read(root.join("ROMs/nes/mine.nes")).unwrap(),
            b"game"
        );
        assert!(!r.folders_made.is_empty());
        // Second run: nothing to make.
        let r2 = prepare(&cat, &opts(&root), &rep).unwrap();
        assert!(r2.folders_made.is_empty());
        // The record says what version it is.
        let text = std::fs::read_to_string(root.join(RECORD)).unwrap();
        assert!(text.contains("\"version\": 2"), "{text}");
    }

    #[test]
    fn the_computer_stays_awake_while_storage_is_prepared() {
        use crate::awake::test::{held, Span};
        let (d, cat) = fixture();
        let (_, _, o) = with_packin(d.path(), b"v1");
        let (rep, span) = Span::reporter();
        prepare(&cat, &o, &rep).unwrap();
        for name in ["storage_layout", "storage_copy", "Preparing storage"] {
            assert_eq!(span.at(name), Some(true), "{name}");
        }
        assert!(!held());
    }

    #[test]
    fn a_storage_preview_never_asks_to_stay_awake() {
        use crate::awake::test::{asked, Span};
        let (d, cat) = fixture();
        let (_, _, mut o) = with_packin(d.path(), b"v1");
        o.dry_run = true;
        let before = asked();
        let (rep, span) = Span::reporter();
        prepare(&cat, &o, &rep).unwrap();
        assert_eq!(span.at("storage_copy"), Some(false));
        assert_eq!(asked(), before);
    }

    /// Passes events on, and takes the card out when the first step starts.
    struct CardTakenOut {
        root: PathBuf,
        sink: std::sync::Arc<dyn crate::events::Sink>,
    }
    impl crate::events::Sink for CardTakenOut {
        fn emit(&self, event: &crate::events::Event) {
            self.sink.emit(event);
            if matches!(event, crate::events::Event::Stage { .. }) {
                let _ = std::fs::remove_dir_all(&self.root);
            }
        }
    }

    #[test]
    fn storage_that_fails_lets_the_computer_sleep_again() {
        use crate::awake::test::{held, Span};
        let (d, cat) = fixture();
        let (root, _, o) = with_packin(d.path(), b"v1");
        let (rep, span) = Span::reporter();
        let rep = rep.wrapped(|sink| std::sync::Arc::new(CardTakenOut { root, sink }));
        let err = prepare(&cat, &o, &rep).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::DriveChanged, "{err:#}");
        assert_eq!(span.at("storage_layout"), Some(true));
        assert!(!held());
    }

    #[test]
    fn packins_refresh_only_the_installers_own_files() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        let pack = d.path().join("packins");
        std::fs::create_dir_all(pack.join("ROMs/gb")).unwrap();
        std::fs::write(pack.join("ROMs/gb/game.gb"), b"v1").unwrap();
        let rep = reporter();
        let mut o = opts(&root);
        o.packins = Some(pack.clone());
        std::fs::create_dir_all(&root).unwrap();
        let r = prepare(&cat, &o, &rep).unwrap();
        assert_eq!(r.copied, ["ROMs/gb/game.gb"]);
        // A new pack-in version refreshes our unmodified copy...
        std::fs::write(pack.join("ROMs/gb/game.gb"), b"v2").unwrap();
        let r = prepare(&cat, &o, &rep).unwrap();
        assert_eq!(r.copied, ["ROMs/gb/game.gb"]);
        assert_eq!(std::fs::read(root.join("ROMs/gb/game.gb")).unwrap(), b"v2");
        // ...but a copy the user changed is kept and reported.
        std::fs::write(root.join("ROMs/gb/game.gb"), b"mine").unwrap();
        std::fs::write(pack.join("ROMs/gb/game.gb"), b"v3").unwrap();
        let r = prepare(&cat, &o, &rep).unwrap();
        assert_eq!(r.kept_changed, ["ROMs/gb/game.gb"]);
        assert_eq!(
            std::fs::read(root.join("ROMs/gb/game.gb")).unwrap(),
            b"mine"
        );
    }

    #[test]
    fn identical_files_are_not_adopted_and_sources_do_not_overwrite_each_other() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        let pack = d.path().join("packins");
        let roms = d.path().join("roms");
        std::fs::create_dir_all(pack.join("ROMs/gb")).unwrap();
        std::fs::create_dir_all(root.join("ROMs/gb")).unwrap();
        std::fs::create_dir_all(roms.join("a/gb")).unwrap();
        std::fs::create_dir_all(roms.join("b/gb")).unwrap();
        // The user's own file, byte-identical to the pack-in: not adopted,
        // so the next pack-in version does not overwrite it.
        std::fs::write(root.join("ROMs/gb/game.gb"), b"v1").unwrap();
        std::fs::write(pack.join("ROMs/gb/game.gb"), b"v1").unwrap();
        // Two ROMs flattening onto one destination: first wins.
        std::fs::write(roms.join("a/gb/dup.gb"), b"AAA").unwrap();
        std::fs::write(roms.join("b/gb/dup.gb"), b"BBB").unwrap();
        let rep = reporter();
        let mut o = opts(&root);
        o.packins = Some(pack.clone());
        o.roms = Some(roms);
        let r = prepare(&cat, &o, &rep).unwrap();
        assert_eq!(r.kept_identical, ["ROMs/gb/game.gb"]);
        assert_eq!(std::fs::read(root.join("ROMs/gb/dup.gb")).unwrap(), b"AAA");
        assert!(r.kept_changed.contains(&"ROMs/gb/dup.gb".to_string()));
        std::fs::write(pack.join("ROMs/gb/game.gb"), b"v2").unwrap();
        let r = prepare(&cat, &o, &rep).unwrap();
        assert!(r.kept_changed.contains(&"ROMs/gb/game.gb".to_string()));
        assert_eq!(std::fs::read(root.join("ROMs/gb/game.gb")).unwrap(), b"v1");
    }

    #[cfg(unix)]
    #[test]
    fn links_on_the_card_are_not_written_through() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        let outside = d.path().join("outside");
        let pack = d.path().join("packins");
        std::fs::create_dir_all(&root).unwrap();
        std::fs::create_dir_all(&outside).unwrap();
        std::fs::create_dir_all(pack.join("ROMs/gb")).unwrap();
        std::fs::write(pack.join("ROMs/gb/game.gb"), b"v1").unwrap();
        std::os::unix::fs::symlink(&outside, root.join("ROMs")).unwrap();
        let rep = reporter();
        let mut o = opts(&root);
        o.packins = Some(pack);
        let r = prepare(&cat, &o, &rep).unwrap();
        assert!(!outside.join("gb/game.gb").exists());
        assert!(r.kept_changed.contains(&"ROMs".to_string()));
        assert!(r.kept_changed.contains(&"ROMs/gb/game.gb".to_string()));
    }

    #[test]
    fn roms_sort_by_folder_then_distinctive_extension_only() {
        let (_d, cat) = fixture();
        assert_eq!(place_rom(&cat, "nes/game.bin").as_deref(), Some("nes"));
        assert_eq!(place_rom(&cat, "NES/game.bin").as_deref(), Some("nes"));
        assert_eq!(place_rom(&cat, "game.n64").as_deref(), Some("n64"));
        // Generic extensions belong to many systems, whatever the intent
        // filters in Nano's list say: reported, not guessed. A real ROM
        // extension the list does not carry is likewise unplaced until a
        // real extension source lands.
        assert_eq!(place_rom(&cat, "game.iso"), None);
        assert_eq!(place_rom(&cat, "game.zip"), None);
        assert_eq!(place_rom(&cat, "game.bin"), None);
        assert_eq!(place_rom(&cat, "game.nes"), None);
        assert_eq!(place_rom(&cat, "notes.txt"), None);
    }

    #[test]
    fn bad_inputs_fail_before_the_card_changes() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(&root).unwrap();
        let rep = reporter();
        let mut o = opts(&root);
        o.roms = Some(d.path().join("nope"));
        assert!(prepare(&cat, &o, &rep).is_err());
        assert!(!root.join("ROMs").exists());
        // An unreadable record is kept, not overwritten.
        std::fs::write(root.join(RECORD), b"\xff\xfe").unwrap();
        assert!(prepare(&cat, &opts(&root), &rep).is_err());
        assert_eq!(std::fs::read(root.join(RECORD)).unwrap(), b"\xff\xfe");
    }

    #[test]
    fn dry_run_writes_nothing() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(&root).unwrap();
        let rep = reporter();
        let mut o = opts(&root);
        o.dry_run = true;
        let r = prepare(&cat, &o, &rep).unwrap();
        assert!(!r.folders_made.is_empty());
        assert!(!root.join("ROMs").exists());
        assert!(!root.join(RECORD).exists());
    }

    /// A record that is a link or a FIFO is refused in the open
    /// itself, never followed and never blocked on.
    #[cfg(unix)]
    #[test]
    fn linked_or_fifo_record_is_refused_not_followed() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(&root).unwrap();
        let rep = reporter();
        // A link to a perfectly valid record elsewhere: still refused.
        let elsewhere = d.path().join("elsewhere.json");
        std::fs::write(&elsewhere, "{\"version\":2,\"files\":{}}").unwrap();
        std::os::unix::fs::symlink(&elsewhere, root.join(RECORD)).unwrap();
        let err = prepare(&cat, &opts(&root), &rep).unwrap_err();
        assert!(err.to_string().contains("not a regular file"), "{err}");
        std::fs::remove_file(root.join(RECORD)).unwrap();
        // A FIFO: refused without blocking for a writer.
        let c = std::ffi::CString::new(root.join(RECORD).as_os_str().as_encoded_bytes()).unwrap();
        // SAFETY: c is NUL-terminated; mkfifo only creates the node.
        assert_eq!(unsafe { libc::mkfifo(c.as_ptr(), 0o600) }, 0);
        let err = prepare(&cat, &opts(&root), &rep).unwrap_err();
        assert!(err.to_string().contains("not a regular file"), "{err}");
        assert!(!root.join("ROMs").exists());
    }

    #[test]
    fn a_different_card_than_previewed_is_refused() {
        // The preview binding: repeating another card's root_id (or
        // claiming the preview reported none when it reported one) is
        // drive_changed before anything is written; repeating the
        // preview's own id prepares.
        let (d, cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(&root).unwrap();
        let rep = reporter();
        let mut o = opts(&root);
        o.dry_run = true;
        let preview = prepare(&cat, &o, &rep).unwrap();
        let mut o = opts(&root);
        o.confirm_root_id = Some("some-other-card".to_string());
        let err = prepare(&cat, &o, &rep).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::DriveChanged);
        assert!(!root.join("ROMs").exists());
        o.confirm_root_id = Some(preview.root_id.clone().unwrap_or_default());
        prepare(&cat, &o, &rep).unwrap();
        assert!(root.join("ROMs").is_dir());
    }

    /// Unix: a folder's identity there is its own; on Windows it is its
    /// drive's, which a test can't swap.
    #[cfg(unix)]
    #[test]
    fn a_card_taken_out_mid_run_gets_nothing_more() {
        use crate::events::{Event, Sink};
        /// Moves the card away as a stage starts, and leaves the empty
        /// mount folder.
        struct TakeOut(PathBuf, &'static str);
        impl Sink for TakeOut {
            fn emit(&self, event: &Event) {
                if matches!(event, Event::Stage { stage, .. } if stage == self.1) {
                    std::fs::rename(&self.0, self.0.with_extension("out")).unwrap();
                    std::fs::create_dir(&self.0).unwrap();
                }
            }
        }
        // A preview too: it would describe one card and name another.
        for (stage, dry_run) in [
            ("storage_layout", false),
            ("storage_copy", false),
            ("storage_copy", true),
        ] {
            let (d, cat) = fixture();
            let root = d.path().join("card");
            let roms = d.path().join("roms");
            std::fs::create_dir_all(roms.join("gb")).unwrap();
            std::fs::write(roms.join("gb/g.gb"), b"rom").unwrap();
            std::fs::create_dir_all(&root).unwrap();
            let mut o = opts(&root);
            o.roms = Some(roms);
            o.dry_run = dry_run;
            let rep = Reporter::new(std::sync::Arc::new(TakeOut(root.clone(), stage)));
            let err = prepare(&cat, &o, &rep).unwrap_err();
            let code = crate::error::code_of(&err).0;
            assert_eq!(code, Code::DriveChanged, "{stage}");
            assert!(std::fs::read_dir(&root).unwrap().next().is_none());
        }
    }

    #[test]
    fn the_card_is_looked_at_again_after_a_source_is_hashed() {
        let (d, _) = fixture();
        let (root, src) = (d.path().join("card"), d.path().join("game.gb"));
        std::fs::create_dir_all(&root).unwrap();
        write(&src, b"rom");
        let card = Card {
            root: &root,
            fat32: false,
            same: &|| Err(anyhow!("taken out")),
        };
        let mut record = Record::default();
        let copied = copy_recorded(
            &card,
            &src,
            None,
            GAME,
            Origin::User,
            &mut record,
            &mut BTreeMap::new(),
            false,
            &mut Bar::new(&reporter(), 3),
        );
        assert!(copied.is_err());
        assert!(record.files.is_empty());
        assert!(std::fs::read_dir(&root).unwrap().next().is_none());
    }

    #[test]
    fn a_kept_packin_holds_no_claim_over_the_users_file() {
        // The pack-in cannot replace the user's different file, so it
        // lands nothing and must hold no claim: the user's own ROM with
        // the pack-in's bytes is then judged against the card (kept,
        // different), not reported identical to a file never written.
        let (d, cat) = fixture();
        let root = d.path().join("card");
        let pack = d.path().join("packins");
        let roms = d.path().join("roms");
        std::fs::create_dir_all(root.join("ROMs/gb")).unwrap();
        std::fs::create_dir_all(pack.join("ROMs/gb")).unwrap();
        std::fs::create_dir_all(roms.join("gb")).unwrap();
        std::fs::write(root.join("ROMs/gb/game.gb"), b"mine").unwrap();
        std::fs::write(pack.join("ROMs/gb/game.gb"), b"v1").unwrap();
        std::fs::write(roms.join("gb/game.gb"), b"v1").unwrap();
        let rep = reporter();
        let mut o = opts(&root);
        o.packins = Some(pack);
        o.roms = Some(roms);
        let r = prepare(&cat, &o, &rep).unwrap();
        assert!(r.kept_identical.is_empty(), "{r:?}");
        assert_eq!(
            r.kept_changed
                .iter()
                .filter(|p| *p == "ROMs/gb/game.gb")
                .count(),
            2
        );
        assert_eq!(
            std::fs::read(root.join("ROMs/gb/game.gb")).unwrap(),
            b"mine"
        );
    }

    #[test]
    fn a_bare_records_uppercase_hash_loads_lowercase() {
        // v1 bare entries compare against sha256_file's lowercase hex
        // like full entries do; a hand-edited upper-case hash is the
        // same file, not a changed one.
        let (d, _cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(&root).unwrap();
        let upper = "A".repeat(64);
        std::fs::write(
            root.join(RECORD),
            format!("{{\"version\":1,\"files\":{{\"ROMs/gb/game.gb\":\"{upper}\"}}}}"),
        )
        .unwrap();
        let record = load_record(&root).unwrap();
        assert_eq!(
            record.files["ROMs/gb/game.gb"].sha256(),
            "a".repeat(64).as_str()
        );
    }

    #[test]
    fn an_unusable_record_says_why() {
        // Not UTF-8 and too large are not "not a regular file"; the
        // refusal carries the reader's own reason.
        let (d, _cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join(RECORD), [0xff, 0xfe]).unwrap();
        let err = load_record(&root).unwrap_err();
        assert!(err.to_string().contains("UTF-8"), "{err}");
        assert!(!err.to_string().contains("not a regular file"), "{err}");
    }

    #[test]
    fn a_rom_keeps_the_folders_below_its_system_folder() {
        let (_d, cat) = fixture();
        let dest = |rel: &str| rom_dest(&cat, rel);
        assert_eq!(
            dest("psx/Game A/disc1.chd").as_deref(),
            Some("ROMs/psx/Game A/disc1.chd")
        );
        assert_eq!(
            dest("collection/PSX/Game B/Game B.m3u").as_deref(),
            Some("ROMs/psx/Game B/Game B.m3u")
        );
        assert_eq!(
            dest("scummvm/monkey/x.scummvm").as_deref(),
            Some("ROMs/scummvm/monkey/x.scummvm")
        );
        assert_eq!(dest("nes/game.bin").as_deref(), Some("ROMs/nes/game.bin"));
        // Placed by its extension alone: by name, in the system folder.
        assert_eq!(dest("misc/game.n64").as_deref(), Some("ROMs/n64/game.n64"));
        assert_eq!(dest("misc/game.iso"), None);
    }

    #[test]
    fn two_multi_disc_games_keep_their_own_discs() {
        // Both games have a disc1.chd; flattened, the second game's disc
        // was never copied and its .m3u started the first game.
        let (d, cat) = fixture();
        let root = d.path().join("card");
        let roms = d.path().join("roms");
        for (game, disc) in [("Game A", b"AAAA"), ("Game B", b"BBBB")] {
            let dir = roms.join("psx").join(game);
            std::fs::create_dir_all(&dir).unwrap();
            std::fs::write(dir.join("disc1.chd"), disc).unwrap();
            std::fs::write(dir.join(format!("{game}.m3u")), b"disc1.chd\n").unwrap();
        }
        std::fs::create_dir_all(&root).unwrap();
        let mut o = opts(&root);
        o.roms = Some(roms);
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert!(r.kept_changed.is_empty(), "{:?}", r.kept_changed);
        assert_eq!(r.copied.len(), 4, "{:?}", r.copied);
        let psx = root.join("ROMs/psx");
        assert_eq!(
            std::fs::read(psx.join("Game A/disc1.chd")).unwrap(),
            b"AAAA"
        );
        assert_eq!(
            std::fs::read(psx.join("Game B/disc1.chd")).unwrap(),
            b"BBBB"
        );
        assert!(psx.join("Game B/Game B.m3u").is_file());
        assert!(!psx.join("disc1.chd").exists());
    }

    #[test]
    fn a_drive_root_is_a_card_and_the_system_root_is_not() {
        // A Windows card root has no parent, which the old check took
        // for "/" and refused: every Windows card failed.
        let windows = [PathBuf::from(r"C:\")];
        assert!(root_allowed(Path::new(r"E:\"), Some(&windows)));
        assert!(!root_allowed(Path::new(r"C:\"), Some(&windows)));
        // The home folder, and a folder that holds it, are no card either;
        // a folder in it may be one's mount point.
        let unix = [PathBuf::from("/"), PathBuf::from("/home/me")];
        for system in ["/", "/home", "/home/me"] {
            assert!(!root_allowed(Path::new(system), Some(&unix)), "{system}");
        }
        for card in ["/media/card", "/home/me/card", "/home/me2"] {
            assert!(root_allowed(Path::new(card), Some(&unix)), "{card}");
        }
        // Which drive is the system's is not known: none is a card.
        assert!(!root_allowed(Path::new(r"E:\"), None));
        #[cfg(windows)]
        assert!(Path::new(r"E:\").parent().is_none());
        #[cfg(unix)]
        {
            let err = prepare(
                &Catalog::bundled().unwrap(),
                &opts(Path::new("/")),
                &reporter(),
            )
            .unwrap_err();
            assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
        }
    }

    #[test]
    fn names_are_measured_in_utf16_units() {
        // 100 CJK characters are 300 bytes but 100 units: a fine name.
        assert!(plain_name(&format!("{}.iso", "\u{30b2}".repeat(100))));
        assert!(plain_name(&"a".repeat(240)));
        assert!(!plain_name(&"a".repeat(241)));
        // An emoji is two units: 121 of them are 242.
        assert!(!plain_name(&"\u{1f3ae}".repeat(121)));
        assert!(plain_name(&"\u{1f3ae}".repeat(120)));
    }

    #[test]
    fn one_large_game_is_not_shown_as_done_while_it_is_copied() {
        let (d, cat) = fixture();
        let (root, roms) = (d.path().join("card"), d.path().join("roms"));
        std::fs::create_dir_all(&root).unwrap();
        write(&roms.join("nes/a.nes"), &[1; 3000]);
        let mut o = opts(&root);
        o.roms = Some(roms);
        // A preview only reads it.
        o.dry_run = true;
        assert_eq!(bar_of(&cat, &o), [(0, 3000), (3000, 3000)]);
        // Read, written, read back.
        o.dry_run = false;
        assert_eq!(
            bar_of(&cat, &o),
            [(0, 3000), (1000, 3000), (2000, 3000), (3000, 3000)]
        );
        // The next run finds it there, and reads both.
        assert_eq!(bar_of(&cat, &o), [(0, 3000), (1500, 3000), (3000, 3000)]);
    }

    #[test]
    fn files_that_are_not_copied_count_with_all_their_bytes() {
        let (d, cat) = fixture();
        let (root, roms) = (d.path().join("card"), d.path().join("roms"));
        // On the card already, another file of that name there, no system
        // for it, and one to copy.
        write(&root.join("ROMs/nes/a.nes"), &[1; 200]);
        write(&root.join("ROMs/nes/b.nes"), b"mine");
        write(&roms.join("nes/a.nes"), &[1; 200]);
        write(&roms.join("nes/b.nes"), &[2; 400]);
        write(&roms.join("nes/c.nes"), &[3; 300]);
        write(&roms.join("mystery.zip"), &[4; 100]);
        let mut o = opts(&root);
        o.roms = Some(roms);
        let done: Vec<u64> = bar_of(&cat, &o)
            .into_iter()
            .map(|(done, total)| {
                assert_eq!(total, 1000);
                done
            })
            .collect();
        assert_eq!(done, [0, 100, 200, 300, 500, 700, 800, 900, 1000]);
    }

    #[test]
    fn packins_are_read_in_the_first_half_of_the_bar() {
        let (d, cat) = fixture();
        let (_, pack, mut o) = with_packin(d.path(), &[1; 600]);
        // Empty ones at the end do not repeat the last event.
        for n in 0..5 {
            write(&pack.join(format!("ROMs/gb/z{n}.gb")), b"");
        }
        let bar = bar_of(&cat, &o);
        assert_eq!(bar, [(0, 1200), (600, 1200), (900, 1200), (1200, 1200)]);
        // A newer one replaces it: the card's file is read too.
        write(&pack.join(GAME), &[2; 600]);
        let bar = bar_of(&cat, &o);
        let done: Vec<u64> = bar.iter().map(|(done, _)| *done).collect();
        assert_eq!(done, [0, 600, 800, 1000, 1200]);
        o.dry_run = true;
        assert_eq!(bar_of(&cat, &o), [(0, 600), (300, 600), (600, 600)]);
    }

    #[test]
    fn the_bar_holds_libraries_of_terabytes() {
        const TB: u64 = 1 << 40;
        let sink = std::sync::Arc::new(EveryProgress::default());
        let rep = Reporter::new(sink.clone());
        let mut bar = Bar::new(&rep, 16 * TB);
        bar.file(12 * TB);
        bar.pass(3);
        bar.moved(6 * TB, 12 * TB);
        bar.finish();
        assert_eq!(
            *sink.0.lock().unwrap(),
            [(0, 16 * TB), (2 * TB, 16 * TB), (12 * TB, 16 * TB)]
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_large_copy_never_runs_far_ahead_of_the_card() {
        use std::io::Write;
        let (d, _) = fixture();
        let path = d.path().join("game.iso");
        let file = std::fs::File::create(&path).unwrap();
        let mut out = KeepUp {
            file: &file,
            step: 4,
            written: 0,
            sent: 0,
            stored: 0,
        };
        let game: Vec<u8> = (0..30).collect();
        for part in game.chunks(3) {
            out.write_all(part).unwrap();
        }
        assert_eq!((out.written, out.sent, out.stored), (30, 24, 18));
        assert_eq!(std::fs::read(&path).unwrap(), game);
    }

    /// Keeps every progress event. It takes longer than the reporter's limit
    /// over each, so none is left out.
    #[derive(Default)]
    struct EveryProgress(std::sync::Mutex<Vec<(u64, u64)>>);
    impl crate::events::Sink for EveryProgress {
        fn emit(&self, event: &crate::events::Event) {
            if let crate::events::Event::Progress { done, total, .. } = event {
                self.0.lock().unwrap().push((*done, *total));
                std::thread::sleep(PAST_THE_LIMIT);
            }
        }
    }
    const PAST_THE_LIMIT: std::time::Duration = std::time::Duration::from_millis(210);

    /// Where the bar was in a run, as (done, total).
    fn bar_of(cat: &Catalog, o: &StorageOptions) -> Vec<(u64, u64)> {
        let sink = std::sync::Arc::new(EveryProgress::default());
        prepare(cat, o, &Reporter::new(sink.clone())).unwrap();
        let shown = sink.0.lock().unwrap();
        shown.clone()
    }

    fn write(path: &Path, bytes: &[u8]) {
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        std::fs::write(path, bytes).unwrap();
    }

    fn sha(bytes: &[u8]) -> String {
        crate::util::sha256_hex(bytes)
    }

    /// The card's record, as JSON.
    fn record_of(root: &Path) -> serde_json::Value {
        serde_json::from_slice(&std::fs::read(root.join(RECORD)).unwrap()).unwrap()
    }

    fn put_record(root: &Path, record: &serde_json::Value) {
        write(&root.join(RECORD), record.to_string().as_bytes());
    }

    const GAME: &str = "ROMs/gb/game.gb";

    /// A card and a pack-in tree whose one game holds `packin`, and the
    /// options that prepare the one from the other.
    fn with_packin(d: &Path, packin: &[u8]) -> (PathBuf, PathBuf, StorageOptions) {
        let (root, pack) = (d.join("card"), d.join("packins"));
        std::fs::create_dir_all(&root).unwrap();
        write(&pack.join(GAME), packin);
        let mut o = opts(&root);
        o.packins = Some(pack.clone());
        (root, pack, o)
    }

    /// Keeps the record as it is while the first pack-in is copied: what a
    /// run cut there would leave.
    struct RecordAtFirstCopy {
        root: PathBuf,
        text: std::sync::Mutex<Option<String>>,
    }
    impl crate::events::Sink for RecordAtFirstCopy {
        fn emit(&self, event: &crate::events::Event) {
            if !matches!(event, crate::events::Event::Progress { .. }) {
                return;
            }
            let mut text = self.text.lock().unwrap();
            if text.is_none() {
                // None before the pack-ins were read.
                *text = std::fs::read_to_string(self.root.join(RECORD)).ok();
                assert!(!self.root.join(GAME).exists());
            }
            std::thread::sleep(PAST_THE_LIMIT);
        }
    }

    #[test]
    fn a_card_another_run_prepares_is_busy() {
        let (d, cat) = fixture();
        let (root, _, o) = with_packin(d.path(), b"v1");
        // The other run's: its half-written copy is no leftover.
        let other = lock_card(&root, root_id(&root).as_deref(), &reporter()).unwrap();
        assert!(other.is_some());
        let theirs = root.join(format!("{GAME}.tmp.1"));
        write(&theirs, b"half");
        let err = prepare(&cat, &o, &reporter()).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::Busy, "{err:#}");
        assert!(theirs.exists());
        assert!(!root.join(GAME).exists());
        assert!(!root.join(RECORD).exists());
        // A preview changes nothing, and another card is free.
        let preview = StorageOptions {
            dry_run: true,
            ..opts(&root)
        };
        prepare(&cat, &preview, &reporter()).unwrap();
        let second = d.path().join("second card");
        std::fs::create_dir_all(&second).unwrap();
        prepare(&cat, &opts(&second), &reporter()).unwrap();
        // The other run ended: its lock is gone with it, though its file in
        // the temporary folder stays.
        drop(other);
        prepare(&cat, &o, &reporter()).unwrap();
        assert!(!theirs.exists());
        assert_eq!(std::fs::read(root.join(GAME)).unwrap(), b"v1");
    }

    /// The app goes away while the first file, of 3 bytes, is copied.
    struct AppGoneInFirstFile;
    impl crate::events::Sink for AppGoneInFirstFile {
        fn emit(&self, event: &crate::events::Event) {
            if let crate::events::Event::Progress { done, .. } = event {
                if *done == 1 {
                    crate::tools::test::PARENT_GONE.with(|g| g.set(true));
                }
                std::thread::sleep(PAST_THE_LIMIT);
            }
        }
    }

    #[test]
    fn a_run_whose_app_is_gone_stops_and_the_next_goes_on() {
        let (d, cat) = fixture();
        let (root, roms) = (d.path().join("card"), d.path().join("roms"));
        std::fs::create_dir_all(&root).unwrap();
        write(&roms.join("nes/a.nes"), b"AAA");
        write(&roms.join("nes/b.nes"), b"BBB");
        let mut o = opts(&root);
        o.roms = Some(roms);
        let rep = Reporter::new(std::sync::Arc::new(AppGoneInFirstFile));
        let err = prepare(&cat, &o, &rep).unwrap_err();
        crate::tools::test::PARENT_GONE.with(|g| g.set(false));
        assert_eq!(crate::error::code_of(&err).0, Code::Cancelled, "{err:#}");
        assert!(root.join("ROMs/nes/a.nes").exists());
        assert!(!root.join("ROMs/nes/b.nes").exists());
        // What was copied is in the record, and the card is free again.
        let record = load_record(&root).unwrap();
        assert!(record.files.contains_key("ROMs/nes/a.nes"));
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.copied, ["ROMs/nes/b.nes"]);
        assert_eq!(r.kept_identical, ["ROMs/nes/a.nes"]);
    }

    #[test]
    fn the_packins_to_write_are_recorded_before_the_first_copy() {
        let (d, cat) = fixture();
        let (root, pack, o) = with_packin(d.path(), b"v1");
        // The user's own file, identical to the pack-in: not to be written.
        write(&root.join("ROMs/gb/own.gb"), b"same");
        write(&pack.join("ROMs/gb/own.gb"), b"same");
        write(&pack.join("README.txt"), b"about");
        let sink = std::sync::Arc::new(RecordAtFirstCopy {
            root: root.clone(),
            text: std::sync::Mutex::new(None),
        });
        prepare(&cat, &o, &Reporter::new(sink.clone())).unwrap();
        let before = sink.text.lock().unwrap().clone().unwrap();
        let before: serde_json::Value = serde_json::from_str(&before).unwrap();
        assert_eq!(before["pending"], serde_json::json!({GAME: sha(b"v1")}));
        assert_eq!(before["files"], serde_json::json!({}));
        // Settled once the phase is over.
        let after = record_of(&root);
        assert!(after.get("pending").is_none(), "{after}");
        assert_eq!(after["files"][GAME]["origin"], "packin");
        assert!(after["files"].get("ROMs/gb/own.gb").is_none(), "{after}");
    }

    #[test]
    fn a_packin_copied_by_a_cut_run_still_refreshes() {
        // The run ended after the file reached its name and before its
        // entry did: the same pack-in is there, then a newer one refreshes
        // it; or the newer one is all the next run ever sees.
        for same_first in [true, false] {
            let (d, cat) = fixture();
            let (root, pack, o) = with_packin(d.path(), b"v1");
            write(&root.join(GAME), b"v1");
            put_record(
                &root,
                &serde_json::json!({"version": 2, "files": {}, "pending": {GAME: sha(b"v1")}}),
            );
            if same_first {
                let r = prepare(&cat, &o, &reporter()).unwrap();
                assert_eq!(r.kept_identical, [GAME]);
            }
            write(&pack.join(GAME), b"v2");
            let r = prepare(&cat, &o, &reporter()).unwrap();
            assert_eq!(r.copied, [GAME]);
            assert!(r.kept_changed.is_empty(), "{r:?}");
            assert_eq!(std::fs::read(root.join(GAME)).unwrap(), b"v2");
        }
    }

    #[test]
    fn a_refresh_that_was_cut_still_refreshes() {
        // Cut after the rename (v2 on the card, v1 recorded) and before it
        // (v1 on the card): either way the next version lands.
        for on_card in [b"v2", b"v1"] {
            let (d, cat) = fixture();
            let (root, _, o) = with_packin(d.path(), b"v3");
            write(&root.join(GAME), on_card);
            let entry = serde_json::json!({"sha256": sha(b"v1"), "origin": "packin"});
            put_record(
                &root,
                &serde_json::json!({"version": 2, "files": {GAME: entry},
                    "pending": {GAME: sha(b"v2").to_uppercase()}}),
            );
            let r = prepare(&cat, &o, &reporter()).unwrap();
            assert_eq!(r.copied, [GAME]);
            assert_eq!(std::fs::read(root.join(GAME)).unwrap(), b"v3");
        }
    }

    #[test]
    fn a_pending_path_with_other_contents_is_the_users() {
        let (d, cat) = fixture();
        let (root, _, mut o) = with_packin(d.path(), b"v2");
        write(&root.join(GAME), b"mine");
        let cut = serde_json::json!({"version": 2, "files": {}, "pending": {GAME: sha(b"v1")}});
        put_record(&root, &cut);
        // A dry run says the same and writes nothing.
        o.dry_run = true;
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.kept_changed, [GAME]);
        assert_eq!(record_of(&root), cut);
        o.dry_run = false;
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.kept_changed, [GAME]);
        assert_eq!(std::fs::read(root.join(GAME)).unwrap(), b"mine");
        assert!(record_of(&root).get("pending").is_none());
    }

    #[test]
    fn a_bad_pending_entry_is_refused() {
        let good = sha(b"v1");
        for (path, hash) in [("../out.gb", good.as_str()), (GAME, "abc")] {
            let (d, cat) = fixture();
            let (root, _, o) = with_packin(d.path(), b"v1");
            let bad = serde_json::json!({"version": 2, "files": {}, "pending": {path: hash}});
            put_record(&root, &bad);
            let err = prepare(&cat, &o, &reporter()).unwrap_err();
            assert!(err.to_string().contains("bad entry"), "{err}");
            assert_eq!(record_of(&root), bad);
            assert!(!root.join("ROMs").exists());
        }
    }

    #[test]
    fn unknown_record_fields_survive_a_rewrite() {
        let (d, cat) = fixture();
        let (root, pack, mut o) = with_packin(d.path(), b"v1");
        write(&root.join(GAME), b"v1");
        let entry = serde_json::json!({"sha256": sha(b"v1"), "origin": "packin", "note": [1, 2]});
        put_record(
            &root,
            &serde_json::json!({"version": 2, "files": {GAME: entry}, "newer": {"a": true}}),
        );
        let kept = |root: &Path, contents: &[u8]| {
            let r = record_of(root);
            assert_eq!(r["newer"], serde_json::json!({"a": true}), "{r}");
            assert_eq!(r["files"][GAME]["note"], serde_json::json!([1, 2]), "{r}");
            assert_eq!(r["files"][GAME]["sha256"], sha(contents), "{r}");
        };
        // Rewritten for another file...
        write(&d.path().join("roms/nes/a.nes"), b"rom");
        o.roms = Some(d.path().join("roms"));
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.copied, ["ROMs/nes/a.nes"]);
        kept(&root, b"v1");
        // ...for a refresh of the entry itself...
        write(&pack.join(GAME), b"v2");
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.copied, [GAME]);
        kept(&root, b"v2");
        // ...and for the user putting the new version there by hand.
        write(&pack.join(GAME), b"v3");
        write(&root.join(GAME), b"v3");
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert!(r.kept_identical.contains(&GAME.to_string()), "{r:?}");
        kept(&root, b"v3");
        // Healed, so the next version refreshes.
        write(&pack.join(GAME), b"v4");
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.copied, [GAME]);
        kept(&root, b"v4");
    }

    #[test]
    fn records_of_another_version_are_refused_and_kept() {
        for record in [
            r#"{"version":0,"files":{}}"#,
            r#"{"version":3,"files":{}}"#,
            r#"{"files":{}}"#,
        ] {
            let (d, cat) = fixture();
            let (root, _, o) = with_packin(d.path(), b"v1");
            write(&root.join(RECORD), record.as_bytes());
            let err = prepare(&cat, &o, &reporter()).unwrap_err();
            assert_eq!(crate::error::code_of(&err).0, Code::BadInput, "{record}");
            let kept = std::fs::read_to_string(root.join(RECORD)).unwrap();
            assert_eq!(kept, record);
            assert!(!root.join("ROMs").exists(), "{record}");
        }
    }

    #[test]
    fn only_a_version_2_record_can_claim_a_packin() {
        // A version 1 record could not name an origin, so one that does is
        // a hand edit: the file stays the user's. The same entry in a
        // version 2 record refreshes.
        for (version, refreshes) in [(1, false), (2, true)] {
            let (d, cat) = fixture();
            let (root, _, o) = with_packin(d.path(), b"v2");
            write(&root.join(GAME), b"v1");
            let entry = serde_json::json!({"sha256": sha(b"v1"), "origin": "packin"});
            put_record(
                &root,
                &serde_json::json!({"version": version, "files": {GAME: entry}}),
            );
            let r = prepare(&cat, &o, &reporter()).unwrap();
            assert_eq!(r.copied == [GAME], refreshes, "{r:?}");
            assert_eq!(r.kept_changed == [GAME], !refreshes, "{r:?}");
            let on_card = std::fs::read(root.join(GAME)).unwrap();
            assert_eq!(on_card == b"v2", refreshes);
        }
    }

    #[test]
    fn bios_files_are_copied_flat_and_never_over_the_users() {
        let (d, cat) = fixture();
        let (root, bios) = (d.path().join("card"), d.path().join("bios"));
        write(&root.join("bios/kept.bin"), b"mine");
        write(&bios.join("kept.bin"), b"other");
        write(&bios.join("a/scph.bin"), b"AAA");
        write(&bios.join("b/scph.bin"), b"BBB");
        let mut o = opts(&root);
        o.bios = Some(bios);
        let r = prepare(&cat, &o, &reporter()).unwrap();
        // The first of two with one name wins; the other is reported.
        assert_eq!(r.copied, ["bios/scph.bin"]);
        assert_eq!(r.kept_changed, ["bios/scph.bin", "bios/kept.bin"]);
        let on_card = |name: &str| std::fs::read(root.join("bios").join(name)).unwrap();
        assert_eq!(on_card("scph.bin"), b"AAA");
        assert_eq!(on_card("kept.bin"), b"mine");
        assert!(!root.join("bios/a").exists());
    }

    #[test]
    fn only_the_packin_layout_crosses() {
        let (d, cat) = fixture();
        let (root, pack, mut o) = with_packin(d.path(), b"v1");
        write(&pack.join("README.txt"), b"about");
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.copied, [GAME]);
        assert_eq!(r.unplaced, ["README.txt"]);
        assert!(!root.join("README.txt").exists());
        // A folder with neither tree is the wrong folder.
        let empty = d.path().join("empty card");
        std::fs::create_dir_all(&empty).unwrap();
        o.root = empty.clone();
        o.packins = Some(pack.join("ROMs"));
        let err = prepare(&cat, &o, &reporter()).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
        assert_eq!(std::fs::read_dir(&empty).unwrap().count(), 0);
    }

    #[test]
    fn an_input_folder_that_overlaps_the_card_is_refused() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(root.join("mine")).unwrap();
        for roms in [root.clone(), root.join("mine"), d.path().to_path_buf()] {
            let mut o = opts(&root);
            o.roms = Some(roms.clone());
            let err = prepare(&cat, &o, &reporter()).unwrap_err();
            let code = crate::error::code_of(&err).0;
            assert_eq!(code, Code::BadInput, "{}", roms.display());
            assert!(!root.join("ROMs").exists());
        }
    }

    /// Folders at every temporary name `copy_via_temp` tries for `dest`:
    /// its copy fails on every host, as root too, and they are no leftover
    /// the sweep takes.
    fn block_temps(dest: &Path) -> Vec<PathBuf> {
        let name = dest.file_name().unwrap().to_str().unwrap();
        let pid = std::process::id();
        let names = (0..100).map(|n| match n {
            0 => format!("{name}.tmp.{pid}"),
            _ => format!("{name}.tmp.{pid}-{n}"),
        });
        let paths: Vec<PathBuf> = names.map(|n| dest.with_file_name(n)).collect();
        for p in &paths {
            std::fs::create_dir_all(p).unwrap();
        }
        paths
    }

    #[test]
    fn a_file_that_cannot_be_written_is_failed_and_the_rest_copied() {
        let (d, cat) = fixture();
        let (root, roms) = (d.path().join("card"), d.path().join("roms"));
        std::fs::create_dir_all(&root).unwrap();
        write(&roms.join("gb/game.gb"), b"rom");
        write(&roms.join("nes/a.nes"), b"other");
        let blocks = block_temps(&root.join(GAME));
        let mut o = opts(&root);
        o.roms = Some(roms);
        let sink = std::sync::Arc::new(crate::events::MemorySink::default());
        let r = prepare(&cat, &o, &Reporter::new(sink.clone())).unwrap();
        assert_eq!(r.failed, [GAME]);
        assert_eq!(r.copied, ["ROMs/nes/a.nes"]);
        assert!(r.kept_changed.is_empty(), "{r:?}");
        assert!(!root.join(GAME).exists());
        assert!(record_of(&root)["files"].get(GAME).is_none());
        // The log says why.
        let events = sink.0.lock().unwrap();
        assert!(events.iter().any(|e| match e {
            crate::events::Event::Log { level, message } => {
                level == "warn" && message.starts_with(GAME)
            }
            _ => false,
        }));
        // With room for it, the next run copies it.
        for p in blocks {
            std::fs::remove_dir(p).unwrap();
        }
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.copied, [GAME]);
        assert!(r.failed.is_empty(), "{r:?}");
    }

    /// Takes away the right to read `path`; `false` when that has no
    /// effect (root).
    #[cfg(unix)]
    fn make_unreadable(path: &Path) -> bool {
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o000)).unwrap();
        std::fs::File::open(path).is_err()
    }

    #[cfg(unix)]
    fn make_readable(path: &Path) {
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o755)).unwrap();
    }

    #[cfg(unix)]
    #[test]
    fn what_cannot_be_read_is_reported_and_the_rest_copied() {
        let (d, cat) = fixture();
        let (root, roms) = (d.path().join("card"), d.path().join("roms"));
        std::fs::create_dir_all(&root).unwrap();
        write(&roms.join("gb/game.gb"), b"rom");
        write(&roms.join("gb/locked.gb"), b"secret");
        write(&roms.join("nes/a.nes"), b"other");
        let (file, folder) = (roms.join("gb/locked.gb"), roms.join("nes"));
        let locked = make_unreadable(&file) && make_unreadable(&folder);
        let mut o = opts(&root);
        o.roms = Some(roms.clone());
        let r = prepare(&cat, &o, &reporter());
        make_readable(&folder);
        if !locked {
            return; // root reads everything
        }
        let r = r.unwrap();
        assert_eq!(r.copied, [GAME]);
        assert_eq!(r.failed, ["ROMs/gb/locked.gb"]);
        assert_eq!(r.unplaced, ["nes"]);
        // The chosen folder itself must be readable, before anything on
        // the card changes.
        let other = d.path().join("other card");
        std::fs::create_dir_all(&other).unwrap();
        o.root = other.clone();
        make_unreadable(&roms);
        let r = prepare(&cat, &o, &reporter());
        make_readable(&roms);
        assert!(r.is_err());
        assert_eq!(std::fs::read_dir(&other).unwrap().count(), 0);
    }

    #[test]
    fn an_operating_systems_own_folders_are_not_the_users_files() {
        let (d, cat) = fixture();
        let (root, drive) = (d.path().join("card"), d.path().join("drive"));
        std::fs::create_dir_all(&root).unwrap();
        write(&drive.join("$RECYCLE.BIN/S-1-5-21/$R1.n64"), b"deleted");
        write(&drive.join("$Recycle.Bin.old/kept.n64"), b"kept");
        write(&drive.join("system volume information/x.n64"), b"system");
        write(&drive.join("lost+found/y.n64"), b"found");
        let mut o = opts(&root);
        o.roms = Some(drive.clone());
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.copied, ["ROMs/n64/kept.n64"]);
        assert!(r.unplaced.is_empty(), "{r:?}");
        o.roms = None;
        o.bios = Some(drive);
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.copied, ["bios/kept.n64"]);
    }

    #[test]
    fn a_stopped_runs_leftovers_are_removed_and_nothing_else_is() {
        let (d, cat) = fixture();
        let (root, _, mut o) = with_packin(d.path(), b"v1");
        write(&d.path().join("roms/gb/new.gb"), b"rom");
        o.roms = Some(d.path().join("roms"));
        let gb = root.join("ROMs/gb");
        // Beside a file that is copied, one already there, and the record.
        write(&gb.join("game.gb"), b"v1");
        let stale = [
            gb.join("new.gb.tmp.999999"),
            gb.join("NEW.gb.tmp.999999-3"),
            gb.join("game.gb.tmp.12"),
            root.join(format!("{RECORD}.tmp.999999")),
        ];
        // No leftover's name, not a destination of this run, or no file.
        let kept = [
            gb.join("new.gb.tmp"),
            gb.join("new.gb.tmp.abc"),
            gb.join("new.gb.tmp.1-x"),
            gb.join("other.gb.tmp.999999"),
        ];
        for p in stale.iter().chain(&kept) {
            write(p, b"part");
        }
        let folder = gb.join("new.gb.tmp.5");
        std::fs::create_dir_all(&folder).unwrap();
        o.dry_run = true;
        prepare(&cat, &o, &reporter()).unwrap();
        assert!(stale.iter().all(|p| p.is_file()));
        o.dry_run = false;
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.copied, ["ROMs/gb/new.gb"]);
        for p in &stale {
            assert!(!p.exists(), "{}", p.display());
        }
        for p in &kept {
            assert!(p.is_file(), "{}", p.display());
        }
        assert!(folder.is_dir());
    }

    #[test]
    fn a_users_file_with_a_leftovers_name_is_kept_when_it_is_known() {
        // A ROM really called `game.gb.tmp.7`, chosen in this run or
        // recorded by an earlier one, is not a leftover of game.gb.
        let (d, cat) = fixture();
        let (root, roms) = (d.path().join("card"), d.path().join("roms"));
        std::fs::create_dir_all(&root).unwrap();
        write(&roms.join("gb/game.gb"), b"rom");
        write(&roms.join("gb/game.gb.tmp.7"), b"named so");
        let mut o = opts(&root);
        o.roms = Some(roms.clone());
        prepare(&cat, &o, &reporter()).unwrap();
        let named = root.join("ROMs/gb/game.gb.tmp.7");
        assert!(named.is_file());
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.kept_identical.len(), 2, "{r:?}");
        std::fs::remove_file(roms.join("gb/game.gb.tmp.7")).unwrap();
        prepare(&cat, &o, &reporter()).unwrap();
        assert!(named.is_file());
    }

    /// What the card's drive reports, until this is dropped.
    struct Space;
    impl Space {
        fn new(free: u64, fat32: bool) -> Self {
            let probe = crate::disk::Probe { free, fat32 };
            crate::disk::test::PROBE.with(|p| *p.borrow_mut() = Some(Ok(probe)));
            Space
        }
    }
    impl Drop for Space {
        fn drop(&mut self) {
            crate::disk::test::PROBE.with(|p| *p.borrow_mut() = None);
        }
    }

    #[test]
    fn files_that_do_not_fit_are_refused_before_the_card_changes() {
        let (d, cat) = fixture();
        let (root, roms) = (d.path().join("card"), d.path().join("roms"));
        std::fs::create_dir_all(&root).unwrap();
        write(&roms.join("gb/a.gb"), &[1; 60]);
        write(&roms.join("gb/b.gb"), &[2; 50]);
        let mut o = opts(&root);
        o.roms = Some(roms);
        let _space = Space::new(109, false);
        for dry_run in [true, false] {
            o.dry_run = dry_run;
            let err = prepare(&cat, &o, &reporter()).unwrap_err();
            assert_eq!(crate::error::code_of(&err).0, Code::NotEnoughSpace);
            assert!(std::fs::read_dir(&root).unwrap().next().is_none());
        }
        // A stopped run's leftover makes room: it goes before the copying.
        let leftover = root.join("ROMs/gb/a.gb.tmp.12");
        write(&leftover, b"x");
        prepare(&cat, &o, &reporter()).unwrap();
        assert!(!leftover.exists());
        // What is on the card already needs none.
        let _space = Space::new(0, false);
        let r = prepare(&cat, &o, &reporter()).unwrap();
        assert_eq!(r.kept_identical.len(), 2, "{r:?}");
    }

    /// Unix: the source is a hole there, not 4 GB on the disk.
    #[cfg(unix)]
    #[test]
    fn a_file_over_4_gb_is_failed_on_a_fat32_card_and_the_rest_copied() {
        let (d, cat) = fixture();
        let (root, roms) = (d.path().join("card"), d.path().join("roms"));
        std::fs::create_dir_all(&root).unwrap();
        write(&roms.join("gb/game.gb"), b"rom");
        let big = std::fs::File::create(roms.join("gb/big.gb")).unwrap();
        big.set_len(FAT32_MAX_FILE + 1).unwrap();
        let mut o = opts(&root);
        o.roms = Some(roms);
        // Room for the small one: the large one is not counted.
        let _space = Space::new(3, true);
        for dry_run in [true, false] {
            o.dry_run = dry_run;
            let r = prepare(&cat, &o, &reporter()).unwrap();
            assert_eq!(r.failed, ["ROMs/gb/big.gb"]);
            assert_eq!(r.copied, [GAME]);
        }
        assert!(!root.join("ROMs/gb/big.gb").exists());
    }

    /// The user's own folder is on the system drive and no card.
    #[cfg(unix)]
    #[test]
    fn the_home_folder_is_refused() {
        let Some(home) = std::env::var_os("HOME") else {
            return;
        };
        let mut o = opts(Path::new(&home));
        o.dry_run = true;
        let err = prepare(&Catalog::bundled().unwrap(), &o, &reporter()).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn mountinfo_fields_unescape() {
        assert_eq!(unescape_mountinfo(r"/media/My\040Card"), "/media/My Card");
        assert_eq!(unescape_mountinfo(r"a\011b\012c\134d"), "a\tb\nc\\d");
        // Not an escape the kernel writes: as it is.
        for text in [r"end\04", r"end\", r"x\999y", r"x\09zy"] {
            assert_eq!(unescape_mountinfo(text), text);
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn the_card_is_found_by_its_own_mount() {
        let at = |mounts: &[&str], root: &str| {
            mount_device_for_path(&mounts.join("\n"), Path::new(root))
        };
        let system = "22 1 259:2 / / rw,relatime shared:1 - ext4 /dev/nvme0n1p2 rw";
        let card = r"90 22 8:17 / /media/u/My\040Card rw,nosuid shared:9 - exfat /dev/sdb1 rw";
        // The deepest mountpoint, in either order; else the one above.
        assert_eq!(at(&[system, card], "/media/u/My Card"), Some((8, 17)));
        assert_eq!(at(&[card, system], "/media/u/My Card/x"), Some((8, 17)));
        assert_eq!(at(&[system, card], "/media/u/Other"), Some((259, 2)));
        // By components: /media/card is not /media/card2's.
        let near = "91 22 8:33 / /media/card rw - vfat /dev/sdc1 rw";
        assert_eq!(at(&[system, near], "/media/card2"), Some((259, 2)));
        // The last of two on one mountpoint is on top.
        let over = "92 91 8:49 / /media/card rw - vfat /dev/sdd1 rw";
        assert_eq!(at(&[near, over], "/media/card"), Some((8, 49)));
        // Spaces the kernel does not escape belong to the name.
        for space in ['\u{3000}', '\u{a0}'] {
            let root = format!("/media/u/My{space}Card");
            let line = format!("93 22 8:65 / {root} rw - exfat /dev/sde1 rw");
            assert_eq!(at(&[system, &line], &root), Some((8, 65)));
        }
        // Lines that are no mount are passed over.
        let bad = [
            "",
            "1 2",
            "1 2 8 / /media/card rw",
            "1 2 a:b / /media/card rw",
        ];
        assert_eq!(at(&bad, "/media/card"), None);
        assert_eq!(at(&[bad[2], bad[3], near], "/media/card"), Some((8, 33)));
        assert_eq!(at(&[], "/media/card"), None);
    }
}
