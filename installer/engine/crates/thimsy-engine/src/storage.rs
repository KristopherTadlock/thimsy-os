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
//! other. Nothing is deleted. Links on either side are never followed:
//! the card contract is regular files and folders only
//! (LIBRARY-FORMAT.md 1.1).

use crate::catalog::Catalog;
use crate::error::EngineError;
use crate::{Code, Reporter};
use anyhow::{bail, Context, Result};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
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
    /// Fields a newer writer added, kept (LIBRARY-FORMAT.md 1.3).
    #[serde(flatten)]
    extra: BTreeMap<String, serde_json::Value>,
}
impl Default for Record {
    fn default() -> Self {
        Record {
            version: 2,
            files: BTreeMap::new(),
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
        for (path, entry) in &self.files {
            if !plain_rel(path)
                || entry.sha256().len() != 64
                || !entry.sha256().bytes().all(|b| b.is_ascii_hexdigit())
            {
                bail!("{RECORD} has a bad entry for {path:?}; refusing to guess from it");
            }
        }
        Ok(())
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
    /// ROMs that could not be placed (unknown or shared extension), and
    /// source files skipped (links, non-regular, unusable names).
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
/// number itself.) A different card mounted at the same path between
/// preview and Prepare changes the token where a volume identity is
/// obtainable; where none is (no udev links), it binds the device and
/// root inode only and a same-reader swap may go undetected, as with
/// a drive serial the host does not report. Remounting the same card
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
        Some(format!("{serial:08x}"))
    }
    #[cfg(not(any(unix, windows)))]
    {
        let _ = root;
        None
    }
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
        let mut fields = line.split_whitespace();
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
fn plain_name(name: &str) -> bool {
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

/// Every regular file under `dir`, sorted, as (absolute, relative) pairs,
/// plus what was skipped. Symlinks are not followed: a link on a card or
/// in a user's folder must not pull the job outside it, and a skipped
/// link is reported, not silently dropped. Non-UTF8 names are reported
/// rather than mangled into a destination another file could claim.
fn walk_files(dir: &Path) -> Result<WalkedFiles> {
    let mut out = Vec::new();
    let mut skipped = Vec::new();
    let mut stack = vec![dir.to_path_buf()];
    while let Some(d) = stack.pop() {
        let mut entries: Vec<_> = std::fs::read_dir(&d)
            .with_context(|| format!("reading {}", d.display()))?
            .collect::<std::io::Result<_>>()?;
        entries.sort_by_key(|e| e.path());
        for e in entries {
            // Relative path from components, never string surgery: a
            // backslash in a Unix name is a name character (and one
            // plain_name rejects), not a separator.
            let rel = e
                .path()
                .strip_prefix(dir)
                .map(|r| {
                    r.components()
                        .map(|c| c.as_os_str().to_string_lossy().into_owned())
                        .collect::<Vec<_>>()
                        .join("/")
                })
                .unwrap_or_default();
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
            let ft = e.file_type()?;
            if ft.is_dir() {
                stack.push(e.path());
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

/// Whether any existing ancestor of `root/rel` (or the destination
/// itself) is a link or not a folder/file as expected: writing through
/// it would leave the card.
fn dest_blocked(root: &Path, rel: &str) -> bool {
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
fn copy_via_temp(src: &Path, dest: &Path, rel: &str, src_hash: &str) -> Result<()> {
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
        std::io::copy(&mut from, &mut to)?;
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
        #[cfg(not(windows))]
        let written = crate::util::sha256_range(&mut to, 0, len, &mut |_, _| {})?;
        drop(to);
        // Windows: reopened unbuffered, so the read-back comes from the
        // card, not the cache the copy just filled.
        #[cfg(windows)]
        let written = sha256_unbuffered(&tmp, len).map_err(|e| {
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

/// The sha256 of the first `len` bytes of `path`, read with
/// FILE_FLAG_NO_BUFFERING: straight from the device, never from the
/// system cache (Windows' counterpart of the fadvise and F_NOCACHE above).
/// Unbuffered reads need a sector-aligned buffer, offset and size: the
/// buffer is aligned to 4 KiB (every sector size up to it) and read in
/// whole 1 MiB steps, so each offset stays aligned; the read at the end
/// of the file returns only what is left. A short read before the end
/// would leave the next offset unaligned, which fails (never a pass).
#[cfg(windows)]
fn sha256_unbuffered(path: &Path, len: u64) -> std::io::Result<String> {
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
    }
    Ok(hasher
        .finalize()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect())
}

/// Copies one file onto the card under the record rules. `claims` is
/// every destination already claimed in this run (case-folded: the card
/// is case-insensitive), so flattening collisions keep the first file
/// and report the rest instead of overwriting.
#[allow(clippy::too_many_arguments)]
fn copy_recorded(
    root: &Path,
    src: &Path,
    rel: &str,
    origin: Origin,
    record: &mut Record,
    claims: &mut BTreeMap<String, String>,
    dry_run: bool,
    rep: &Reporter,
) -> Result<CopyOutcome> {
    if rel == RECORD || !plain_rel(rel) || dest_blocked(root, rel) {
        return Ok(CopyOutcome::KeptChanged);
    }
    let dest = root.join(rel);
    let src_hash = crate::util::sha256_file(src, |_, _| {})?;
    if let Some(claimed) = claims.get(&rel.to_lowercase()) {
        return Ok(if *claimed == src_hash {
            CopyOutcome::Identical
        } else {
            CopyOutcome::KeptChanged
        });
    }
    claims.insert(rel.to_lowercase(), src_hash.clone());
    if dest.is_file() {
        let cur = crate::util::sha256_file(&dest, |_, _| {})?;
        if cur == src_hash {
            // Already there: not adopted. But when the record already
            // credits this path to the pack-ins, heal its hash: a run
            // cut between rename and record flush otherwise wedges
            // every later refresh.
            if origin == Origin::Packin {
                if let Some(RecordEntry::Full { sha256, origin: o }) = record.files.get_mut(rel) {
                    if *o == Origin::Packin {
                        *sha256 = src_hash.clone();
                    }
                }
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
        // One file's failure (full card, read-only file) is reported,
        // not fatal to the rest of the job.
        if let Err(e) = copy_via_temp(src, &dest, rel, &src_hash) {
            rep.warn(format!("{rel}: {e:#}"));
            claims.remove(&rel.to_lowercase());
            return Ok(CopyOutcome::KeptChanged);
        }
    }
    record.files.insert(
        rel.to_string(),
        RecordEntry::Full {
            sha256: src_hash,
            origin,
        },
    );
    Ok(CopyOutcome::Copied)
}

enum CopyOutcome {
    Copied,
    Identical,
    KeptChanged,
}

fn tally(report: &mut StorageReport, rel: String, outcome: CopyOutcome) {
    match outcome {
        CopyOutcome::Copied => report.copied.push(rel),
        CopyOutcome::Identical => report.kept_identical.push(rel),
        CopyOutcome::KeptChanged => report.kept_changed.push(rel),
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
    Ok(record)
}

fn write_record(root: &Path, record: &Record) -> Result<()> {
    let text = serde_json::to_string_pretty(record)?;
    let dest = root.join(RECORD);
    let mut tmp = root.join(format!("{RECORD}.tmp.{}", std::process::id()));
    let mut f = None;
    for n in 0..16 {
        match std::fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&tmp)
        {
            Ok(file) => {
                f = Some(file);
                break;
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
                tmp = root.join(format!("{RECORD}.tmp.{}-{n}", std::process::id()));
            }
            Err(e) => return Err(e).context(format!("writing {RECORD} on the card")),
        }
    }
    let mut f = f.with_context(|| format!("writing {RECORD} on the card"))?;
    use std::io::Write;
    let result = (|| -> Result<()> {
        f.write_all(text.as_bytes())?;
        f.sync_all()?;
        drop(f);
        std::fs::rename(&tmp, &dest)?;
        #[cfg(unix)]
        if let Ok(d) = std::fs::File::open(root) {
            let _ = d.sync_all();
        }
        Ok(())
    })();
    if result.is_err() {
        let _ = std::fs::remove_file(&tmp);
    }
    result
}

/// This computer's system root, canonical: `/`, or on Windows the system
/// drive's root (`%SystemDrive%\`).
fn system_root() -> Option<PathBuf> {
    #[cfg(windows)]
    {
        let mut root = PathBuf::from(std::env::var_os("SystemDrive")?);
        root.push("\\");
        std::fs::canonicalize(root).ok()
    }
    #[cfg(not(windows))]
    {
        Some(PathBuf::from("/"))
    }
}

/// Whether a canonical card root may be prepared: anything but the
/// system root. A drive root such as `E:\` is a card on Windows (its
/// `parent()` is None, so that is no test for "/").
fn root_allowed(canon_root: &Path, system_root: Option<&Path>) -> bool {
    system_root != Some(canon_root)
}

/// Runs the Prepare-storage job on a mounted card root.
pub fn prepare(cat: &Catalog, opts: &StorageOptions, rep: &Reporter) -> Result<StorageReport> {
    let allowed =
        std::fs::canonicalize(&opts.root).is_ok_and(|c| root_allowed(&c, system_root().as_deref()));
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
            walked.push(Some(walk_files(dir)?));
        } else {
            walked.push(None);
        }
    }
    let [packins, roms, bios] = <[Option<_>; 3]>::try_from(walked).unwrap();
    if let Some((files, _)) = &packins {
        if !files
            .iter()
            .any(|(_, rel)| rel.starts_with("ROMs/") || rel.starts_with("ES-DE/"))
        {
            return Err(EngineError::new(
                Code::BadInput,
                "that pack-in folder holds no ROMs/ or ES-DE/ tree; nothing was written",
            )
            .into());
        }
    }
    let mut record = load_record(&opts.root)?;
    // The binding again, with the walk behind us and the first write
    // ahead: the card at this path must still be the previewed one.
    check_root_id(opts)?;
    let mut report = StorageReport {
        root_id,
        ..StorageReport::default()
    };
    let mut claims: BTreeMap<String, String> = BTreeMap::new();
    let mut written = serde_json::to_string(&record).unwrap_or_default();
    let flush = |record: &Record, written: &mut String| -> Result<()> {
        if opts.dry_run {
            return Ok(());
        }
        let text = serde_json::to_string(record).unwrap_or_default();
        if text != *written {
            write_record(&opts.root, record)?;
            *written = text;
        }
        Ok(())
    };

    let run = (|| -> Result<()> {
        rep.stage("storage_layout", "Preparing storage");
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

        if let Some((files, skipped)) = &packins {
            rep.stage("storage_copy", "Preparing storage");
            report.unplaced.extend(skipped.iter().cloned());
            for (i, (src, rel)) in files.iter().enumerate() {
                rep.progress("Preparing storage", i as u64 + 1, files.len() as u64);
                // Only the pack-in layout crosses: ROMs/ and ES-DE/.
                // Anything else is reported, not silently dropped.
                if !(rel.starts_with("ROMs/") || rel.starts_with("ES-DE/")) {
                    report.unplaced.push(rel.clone());
                    continue;
                }
                let outcome = copy_recorded(
                    &opts.root,
                    src,
                    rel,
                    Origin::Packin,
                    &mut record,
                    &mut claims,
                    opts.dry_run,
                    rep,
                )?;
                tally(&mut report, rel.clone(), outcome);
            }
            flush(&record, &mut written)?;
        }

        if let Some((files, skipped)) = &roms {
            rep.stage("storage_copy", "Preparing storage");
            report.unplaced.extend(skipped.iter().cloned());
            for (i, (src, rel)) in files.iter().enumerate() {
                rep.progress("Preparing storage", i as u64 + 1, files.len() as u64);
                match rom_dest(cat, rel) {
                    Some(dest_rel) => {
                        let outcome = copy_recorded(
                            &opts.root,
                            src,
                            &dest_rel,
                            Origin::User,
                            &mut record,
                            &mut claims,
                            opts.dry_run,
                            rep,
                        )?;
                        tally(&mut report, dest_rel, outcome);
                    }
                    None => report.unplaced.push(rel.clone()),
                }
            }
            flush(&record, &mut written)?;
        }

        if let Some((files, skipped)) = &bios {
            rep.stage("storage_copy", "Preparing storage");
            report.unplaced.extend(skipped.iter().cloned());
            for (i, (src, rel)) in files.iter().enumerate() {
                rep.progress("Preparing storage", i as u64 + 1, files.len() as u64);
                let name = rel.rsplit('/').next().unwrap_or(rel).to_string();
                let dest_rel = format!("bios/{name}");
                let outcome = copy_recorded(
                    &opts.root,
                    src,
                    &dest_rel,
                    Origin::User,
                    &mut record,
                    &mut claims,
                    opts.dry_run,
                    rep,
                )?;
                tally(&mut report, dest_rel, outcome);
            }
            flush(&record, &mut written)?;
        }
        Ok(())
    })();
    // Whatever was copied before a failure is still recorded, so a
    // refreshed pack-in is not wedged as "user changed" forever.
    let flushed = flush(&record, &mut written);
    run?;
    flushed?;
    if !opts.dry_run && !opts.root.join(RECORD).exists() {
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
        assert!(root_allowed(Path::new(r"E:\"), Some(Path::new(r"C:\"))));
        assert!(!root_allowed(Path::new(r"C:\"), Some(Path::new(r"C:\"))));
        assert!(!root_allowed(Path::new("/"), Some(Path::new("/"))));
        assert!(root_allowed(Path::new("/media/card"), Some(Path::new("/"))));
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
    fn progress_counts_files_not_one_event_each_at_100_percent() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        let roms = d.path().join("roms");
        std::fs::create_dir_all(roms.join("gb")).unwrap();
        for n in 0u8..3 {
            std::fs::write(roms.join(format!("gb/g{n}.gb")), [n]).unwrap();
        }
        std::fs::create_dir_all(&root).unwrap();
        let mut o = opts(&root);
        o.roms = Some(roms);
        let sink = std::sync::Arc::new(crate::events::MemorySink::default());
        let rep = Reporter::new(sink.clone());
        prepare(&cat, &o, &rep).unwrap();
        let events = sink.0.lock().unwrap();
        let last = events
            .iter()
            .rev()
            .map(|e| serde_json::to_value(e).unwrap())
            .find(|v| v["type"] == "progress")
            .unwrap();
        assert_eq!(last["done"], 3, "{last}");
        assert_eq!(last["total"], 3, "{last}");
    }
}
