//! The card assembler and the card write job (D13, linux-cfw-flow 5.4): a
//! Thimsy Linux card made from its release parts, each streamed from the
//! release straight onto the card (or from the kept copy) and checked, the
//! info partition made with the device's firmware, the games drive made, a
//! fresh partition table with the card's own random GUIDs written last
//! (OA-9), then ejected.
//!
//! As much of the device's first-start work as can be done here is done
//! here (OA-66 A65), so D60firstboot finds nothing to do on a card this
//! writes: random GUIDs (its step R); the games drive, exFAT `THIMSY` from
//! the layout's games start to the card's last usable sector, as GPT entry 6
//! named `games` and typed Microsoft basic data (its steps 1 to 3); the
//! backup GPT at the card's end (its step 0); and info typed Linux reserved
//! (its step 4). Keeping the games drive (OA-7), entry 6 covers the kept
//! exFAT, as D60firstboot re-adopts one. D60firstboot stays the fallback
//! for cards written by other tools, and for a card this leaves without a
//! games entry: `card-assemble`'s images, a card with less than 64 MiB
//! after the games start, and a kept exFAT that reaches into the card's
//! last sectors.
//!
//! The order keeps a card that fails half-way blank to every computer and
//! handheld, never half-bootable: the old partition tables are wiped first,
//! the first MiB (protective MBR, primary GPT and the start of the boot
//! loader) is held back in memory, and only its write, the very last one,
//! makes the card a card. The games drive's main boot region is the last of
//! its writes, so a format that stops half-way leaves no exFAT. Keeping the
//! games drive (OA-7), nothing is written inside it, so a keep run that
//! fails or is stopped leaves it whole: the card then has no table, `drives`
//! still finds the games drive by its exFAT, and the retry keeps it.
//!
//! Only cards with 512-byte sectors are written (every SD card and reader
//! reports them); others are `unsupported_host`.
//!
//! `card-assemble` runs the same assembler into a regular file, for the
//! release build's complete images and its parity check against genimage:
//! the image only, its backup GPT at the image's end, no games drive.

use crate::bmap::{self, Bmap};
use crate::catalog::Artifact;
use crate::drives::{self, DriveHost, Needs, RawDisk, Target};
use crate::error::{code_of, Code, EngineError};
use crate::events::Reporter;
use crate::exfat;
use crate::fatpack;
use crate::fetch::{self, Cache};
use crate::gpt::{self, Guid};
use crate::linuxcat::{Cards, Device, Firmware, Layout, Pack, Part, INFO, MIB};
use crate::util;
use anyhow::{Context, Result};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::collections::BTreeMap;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::Duration;

/// The first MiB is held back until the very end.
pub const HOLD: u64 = MIB;
/// Bytes written or read at a time.
const BLOCK: usize = 4 << 20;
/// Size of each capacity-probe block.
const PROBE_BLOCK: usize = 64 << 10;
/// Probe positions spread over the probed range (besides its last MiB).
const PROBE_SPREAD: u64 = 8;
/// Attempts per address for a part that fails to download.
const ATTEMPTS: u32 = 3;
/// Longest wait for a server's answer or the next piece of a part.
const READ_TIMEOUT: Duration = Duration::from_secs(60);
/// The only sector size cards are written with.
const SECTOR: u64 = 512;
/// A run's temporary downloads older than this are another run's leftovers.
const STALE_SECS: u64 = 24 * 60 * 60;
/// Temporary download folders are `thimsy-card-<pid>-<seconds>`.
const TEMP_PREFIX: &str = "thimsy-card-";

/// The games drive's exFAT label (D60firstboot's `THIMSY_GAMES_LABEL`).
pub const GAMES_LABEL: &str = "THIMSY";
/// Its GPT entry's name (`THIMSY_GAMES_NAME`).
pub const GAMES_NAME: &str = "games";
/// Its entry number (D60firstboot's `GAMES_N`), after the image's five;
/// info is the one before it (`INFO_N`).
pub const GAMES_ENTRY: usize = 6;
/// With less room than this after the games start, no games drive is made
/// (`THIMSY_GAMES_MIN_MIB`).
pub const GAMES_MIN_BYTES: u64 = 64 * MIB;

/// The games drive a write leaves on the card (OA-66 A65, OA-7).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Games {
    /// Made now, this many bytes from the games start to the card's last
    /// usable sector: exFAT [`GAMES_LABEL`], entry [`GAMES_ENTRY`].
    Make(u64),
    /// The card's own, kept: entry [`GAMES_ENTRY`] over its exFAT, this
    /// many bytes, as D60firstboot re-adopts one.
    Keep(u64),
    /// None in the table: the image's five entries, its backup GPT at the
    /// image's end, and D60firstboot makes the games drive, or adopts the
    /// kept one, at the first start.
    FirstStart,
}

impl Games {
    /// The games entry's length, when the table has one.
    pub fn bytes(self) -> Option<u64> {
        match self {
            Games::Make(b) | Games::Keep(b) => Some(b),
            Games::FirstStart => None,
        }
    }

    /// As the result's `games_drive` says it.
    pub fn as_str(self) -> &'static str {
        match self {
            Games::Make(_) => "made",
            Games::Keep(_) => "kept",
            Games::FirstStart => "first_start",
        }
    }
}

/// The games drive for a card of `card_bytes` with `layout`: `kept` is the
/// size of the exFAT kept at the games start (keep mode), None otherwise.
/// D60firstboot reads entries 5 and 6, so the layout must have info as its
/// fifth and last entry; a made drive needs [`GAMES_MIN_BYTES`]; a kept one
/// must end by the card's last usable sector, where the backup GPT starts.
pub fn games_plan(layout: &Layout, card_bytes: u64, kept: Option<u64>) -> Games {
    let start = layout.games_start;
    let end = gpt::usable_end(card_bytes, SECTOR);
    let numbered = layout.entries.len() == GAMES_ENTRY - 1
        && layout
            .info_entry()
            .is_some_and(|(i, _)| i + 1 == GAMES_ENTRY - 1);
    let aligned = start % SECTOR == 0 && card_bytes % SECTOR == 0;
    if !numbered || !aligned || start < layout.image_bytes {
        return Games::FirstStart;
    }
    match kept {
        Some(bytes) => {
            let fits = start.checked_add(bytes).is_some_and(|e| e <= end);
            if bytes > 0 && bytes % SECTOR == 0 && fits {
                Games::Keep(bytes)
            } else {
                Games::FirstStart
            }
        }
        None => {
            let room = end.saturating_sub(start);
            if room >= GAMES_MIN_BYTES {
                Games::Make(room)
            } else {
                Games::FirstStart
            }
        }
    }
}

/// What to do with a games drive found on the card (OA-7).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LibraryChoice {
    Keep,
    Erase,
    /// Neither was asked for: fine only when the card has none.
    Unset,
}

#[derive(Debug, Clone)]
pub struct WriteOptions {
    pub device: String,
    pub drive: String,
    pub fingerprint: String,
    pub library: LibraryChoice,
    pub packs: Vec<String>,
    pub keep_in: Option<PathBuf>,
    pub verify: bool,
    pub dry_run: bool,
    /// The drive's size in whole GB as the user typed it: required to write
    /// a drive `drives` marks `typed`.
    pub confirm_size: Option<u64>,
}

#[derive(Debug, Clone)]
pub struct AssembleOptions {
    pub device: String,
    pub out: PathBuf,
    /// The release's pinned GUIDs instead of random ones (the parity check).
    pub pinned_guids: bool,
    /// The device's firmware in the info partition (off: README only, as
    /// genimage's image has it).
    pub firmware: bool,
}

/// A file's name in a download cache: the start of its sha256 and its own
/// name, so files with one name and different contents differ, and a file
/// two devices share is kept once.
pub fn cached_as(sha256: &str, file: &str) -> String {
    format!("{}-{file}", sha256.get(..16).unwrap_or(sha256))
}

/// A firmware file's name in a download cache.
pub fn cache_name(f: &Firmware) -> String {
    let base = f.path.rsplit('/').next().unwrap_or(&f.path);
    cached_as(&f.sha256, base)
}

/// A part's compressed file, as the download cache keeps it.
fn part_artifact(part: &Part) -> Artifact {
    let name = cached_as(&part.sha256, &part.file);
    artifact(&part.name, &name, part.bytes, &part.sha256, &part.urls)
}

/// A part's bmap, as the download cache keeps it.
fn bmap_artifact(part: &Part) -> Artifact {
    let b = &part.bmap;
    artifact(&b.file, &cached_as(&b.sha256, &b.file), b.bytes, &b.sha256, &b.urls)
}

fn artifact(id: &str, file: &str, bytes: u64, sha256: &str, urls: &[String]) -> Artifact {
    Artifact {
        id: id.to_string(),
        file: file.to_string(),
        size: bytes,
        sha256: sha256.to_string(),
        urls: urls.to_vec(),
        note: None,
    }
}

/// A release whose files don't check out.
fn bad_release(message: impl Into<String>) -> anyhow::Error {
    EngineError::new(Code::BadPackage, message)
        .hint("This Thimsy Linux release can't be used. Report it, then try again with the next release.")
        .into()
}

fn protected(drive: &str) -> anyhow::Error {
    EngineError::new(Code::DriveProtected, format!("{drive} is write-protected"))
        .hint("The card is write-protected. Slide the card's lock switch up, then try again.")
        .into()
}

fn changed(message: impl Into<String>) -> anyhow::Error {
    EngineError::new(Code::DriveChanged, message)
        .hint("The card was removed or changed. Choose it again.")
        .into()
}

fn verify_failed(message: impl Into<String>) -> anyhow::Error {
    EngineError::new(Code::VerifyFailed, message)
        .hint("The card doesn't read back what was written. It may be failing: try again, or choose another card.")
        .into()
}

/// A target's error as a card write error, unless it already has a code.
fn write_failed(e: anyhow::Error) -> anyhow::Error {
    if code_of(&e).0 != Code::Internal {
        return e;
    }
    EngineError::new(Code::WriteFailed, format!("the card couldn't be written: {e:#}"))
        .hint("The card couldn't be written. Try again, or choose another card.")
        .into()
}

/// A target's read error while checking the card.
fn read_failed(e: anyhow::Error) -> anyhow::Error {
    if code_of(&e).0 != Code::Internal {
        return e;
    }
    verify_failed(format!("the card couldn't be read back: {e:#}"))
}

/// A folder removed when dropped (the downloads of a run that keeps no
/// copy).
struct TempDir(PathBuf);

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

/// Where a run's downloads go: `<keep_in>/cache/linux`, or a temporary
/// folder removed at the end.
struct Downloads {
    cache: Cache,
    kept: bool,
    _temp: Option<TempDir>,
}

impl Downloads {
    fn new(keep_in: Option<&Path>) -> Result<Downloads> {
        match keep_in {
            Some(dir) => Ok(Downloads {
                cache: Cache::new(dir.join("cache").join("linux"), Vec::new())?,
                kept: true,
                _temp: None,
            }),
            None => {
                let temp = std::env::temp_dir();
                let now = util::now_secs();
                remove_stale_downloads(&temp, now, &process_running);
                let dir = temp.join(format!("{TEMP_PREFIX}{}-{now}", std::process::id()));
                let cache = Cache::new(dir.clone(), Vec::new())?;
                Ok(Downloads {
                    cache,
                    kept: false,
                    _temp: Some(TempDir(dir)),
                })
            }
        }
    }
}

/// Removes the temporary download folders in `temp` that runs left behind
/// (a run that was killed never removes its own): those made more than a
/// day before `now`, and those whose process isn't `running`. Only real
/// folders, never a link to one.
pub(crate) fn remove_stale_downloads(temp: &Path, now: u64, running: &dyn Fn(u32) -> bool) {
    let Ok(entries) = std::fs::read_dir(temp) else {
        return;
    };
    for e in entries.flatten() {
        let name = e.file_name();
        let Some((pid, made)) = name
            .to_str()
            .and_then(|n| n.strip_prefix(TEMP_PREFIX))
            .and_then(|rest| rest.split_once('-'))
        else {
            continue;
        };
        let (Ok(pid), Ok(made)) = (pid.parse::<u32>(), made.parse::<u64>()) else {
            continue;
        };
        if now.saturating_sub(made) <= STALE_SECS && running(pid) {
            continue;
        }
        if e.file_type().is_ok_and(|t| t.is_dir()) {
            let _ = std::fs::remove_dir_all(e.path());
        }
    }
}

/// Whether a process with this id is running (one this user may not
/// signal counts as running).
#[cfg(unix)]
fn process_running(pid: u32) -> bool {
    let Ok(pid) = libc::pid_t::try_from(pid) else {
        return false;
    };
    if pid <= 0 {
        return false;
    }
    // SAFETY: signal 0 only checks that the process exists.
    let alive = unsafe { libc::kill(pid, 0) == 0 };
    alive || std::io::Error::last_os_error().raw_os_error() == Some(libc::EPERM)
}

/// Whether a process with this id is running (one this user may not open
/// counts as running).
#[cfg(windows)]
fn process_running(pid: u32) -> bool {
    use windows_sys::Win32::Foundation::{CloseHandle, GetLastError, ERROR_ACCESS_DENIED};
    use windows_sys::Win32::System::Threading::{
        GetExitCodeProcess, OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION,
    };
    /// GetExitCodeProcess's code for a process that hasn't ended.
    const STILL_ACTIVE: u32 = 259;
    // SAFETY: plain Win32 calls; the handle opened here is closed here.
    unsafe {
        let h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid);
        if h.is_null() {
            return GetLastError() == ERROR_ACCESS_DENIED;
        }
        let mut code = 0u32;
        let ok = GetExitCodeProcess(h, &mut code) != 0;
        CloseHandle(h);
        !ok || code == STILL_ACTIVE
    }
}

/// Elsewhere every folder counts as in use until it is a day old.
#[cfg(not(any(unix, windows)))]
fn process_running(_pid: u32) -> bool {
    true
}

/// A card's firmware, by sha256, downloaded and checked.
type FirmwareData = BTreeMap<String, Vec<u8>>;

/// Downloads every firmware file of `files` (each from its addresses in
/// order, checked by size and sha256), `thimsy-release` files out of the
/// release's fixes tar.
fn fetch_firmware(
    cards: &Cards,
    files: &[&Firmware],
    dl: &Downloads,
    rep: &Reporter,
) -> Result<FirmwareData> {
    let mut data = FirmwareData::new();
    let mut fixes: Option<crate::bundle::Bundle> = None;
    for f in files {
        if f.link_to.is_some() || data.contains_key(&f.sha256) {
            continue;
        }
        let bytes = if f.source.kind == "thimsy-release" {
            if fixes.is_none() {
                let t = cards
                    .fixes
                    .as_ref()
                    .context("the cards file lists no fixes tar")?;
                let name = cached_as(&t.sha256, &t.file);
                let a = artifact(&t.file, &name, t.bytes, &t.sha256, &t.urls);
                let path = dl.cache.get(&a, rep)?;
                let span = crate::archive::Span::whole(&path)?;
                fixes = Some(crate::bundle::Bundle::index(&[span])?);
            }
            let index = fixes.as_ref().expect("set above");
            let member = f.source.member.as_deref().unwrap_or(&f.sha256);
            let m = index.get(member).ok_or_else(|| {
                bad_release(format!("the fixes tar has no {member} for {}", f.path))
            })?;
            let mut buf = Vec::new();
            crate::archive::MultiVolume::open_spans(&m.spans)?.read_to_end(&mut buf)?;
            buf
        } else {
            let a = artifact(&f.path, &cache_name(f), f.bytes, &f.sha256, &f.urls);
            let path = dl.cache.get(&a, rep)?;
            std::fs::read(&path).with_context(|| format!("reading {}", path.display()))?
        };
        if bytes.len() as u64 != f.bytes || util::sha256_hex(&bytes) != f.sha256 {
            return Err(EngineError::new(
                Code::HashMismatch,
                format!("{} isn't the file the release lists", f.path),
            )
            .hint("The download was damaged. Try again: it will be downloaded again from the start.")
            .into());
        }
        data.insert(f.sha256.clone(), bytes);
    }
    for f in files {
        if !data.contains_key(&f.sha256) {
            anyhow::bail!("{} links to a file this card doesn't have", f.path);
        }
    }
    Ok(data)
}

/// The info partition's volume for a card.
fn make_info(
    cards: &Cards,
    d: &Device,
    layout: &Layout,
    packs: &[&Pack],
    files: &[&Firmware],
    data: Option<&FirmwareData>,
) -> Result<Vec<u8>> {
    let spec = cards.info_spec(d, layout)?;
    let readme = cards.readme(d, layout)?;
    let json = cards.firmware_json(d, packs, files);
    let mut fs = vec![fatpack::File {
        path: "README.TXT".into(),
        len: readme.len() as u64,
        data: &readme,
        attr: 0,
    }];
    if let Some(data) = data {
        for f in files {
            fs.push(fatpack::File {
                path: format!("firmware/{}", f.path),
                len: f.bytes,
                data: &data[&f.sha256],
                attr: 0,
            });
        }
        fs.push(fatpack::File {
            path: "firmware.json".into(),
            len: json.len() as u64,
            data: &json,
            attr: fatpack::ATTR_HIDDEN | fatpack::ATTR_SYSTEM,
        });
    }
    let dirs = [fatpack::Dir {
        path: "firmware".into(),
        attr: fatpack::ATTR_HIDDEN | fatpack::ATTR_SYSTEM,
    }];
    fatpack::make(&spec, &fs, &dirs)
}

/// A card being assembled: writes below [`HOLD`] are kept in memory until
/// [`Card::finish_first_mib`]; everything else goes to the target.
struct Card<'t> {
    t: &'t mut dyn Target,
    held: Vec<u8>,
    ss: u64,
}

impl<'t> Card<'t> {
    fn new(t: &'t mut dyn Target) -> Card<'t> {
        let ss = t.sector_bytes();
        Card {
            t,
            held: vec![0u8; HOLD as usize],
            ss,
        }
    }

    /// Writes `data` (a whole number of sectors) at `offset`.
    fn write(&mut self, offset: u64, data: &[u8]) -> Result<()> {
        let end = util::add(offset, data.len() as u64)?;
        let mut from = 0usize;
        if offset < HOLD {
            let n = (HOLD.min(end) - offset) as usize;
            self.held[offset as usize..offset as usize + n].copy_from_slice(&data[..n]);
            from = n;
        }
        if from < data.len() {
            let at = offset + from as u64;
            self.t.write_at(at, &data[from..]).map_err(write_failed)?;
        }
        Ok(())
    }

    /// Reads `len` bytes (a whole number of sectors) at `offset`, the held
    /// back ones from memory.
    fn read(&mut self, offset: u64, len: usize) -> Result<Vec<u8>> {
        let end = util::add(offset, len as u64)?;
        let mut out = vec![0u8; len];
        let mut from = 0usize;
        if offset < HOLD {
            let n = (HOLD.min(end) - offset) as usize;
            out[..n].copy_from_slice(&self.held[offset as usize..offset as usize + n]);
            from = n;
        }
        if from < len {
            let at = offset + from as u64;
            self.t.read_at(at, &mut out[from..]).map_err(read_failed)?;
        }
        Ok(out)
    }

    fn flush(&mut self) -> Result<()> {
        self.t.flush().map_err(write_failed)
    }

    /// Writes `data` straight to the card, flushes, reads it back and
    /// compares.
    fn write_checked(&mut self, offset: u64, data: &[u8], what: &str) -> Result<()> {
        self.t.write_at(offset, data).map_err(write_failed)?;
        self.flush()?;
        let mut back = vec![0u8; data.len()];
        self.t.read_at(offset, &mut back).map_err(read_failed)?;
        if back != data {
            return Err(verify_failed(format!("{what} doesn't read back as written")));
        }
        Ok(())
    }

    /// The last write: the held-back first MiB, with the primary GPT in it.
    fn finish_first_mib(&mut self, primary: &[u8]) -> Result<()> {
        self.held[..primary.len()].copy_from_slice(primary);
        let held = std::mem::take(&mut self.held);
        let r = self.write_checked(0, &held, "the card's first MiB");
        self.held = held;
        r
    }
}

/// Makes the games drive: exFAT [`GAMES_LABEL`] of `bytes` at `start`, its
/// FAT's unused part zeroed, every other part written straight to the card
/// and read back, the main boot region last; then checks it as
/// D60firstboot does before it adopts a drive.
fn make_games(card: &mut Card, start: u64, bytes: u64) -> Result<()> {
    let mut serial = [0u8; 4];
    gpt::fill_random(&mut serial)?;
    let f = exfat::format(bytes, start, GAMES_LABEL, u32::from_le_bytes(serial))
        .context("making the games drive")?;
    for &(at, len) in &f.zeros {
        zero(card.t, start + at, len)?;
    }
    for (at, data) in &f.regions {
        card.write_checked(start + at, data, "the games drive")?;
    }
    match exfat_volume(card.t, start)? {
        Some(v) if v.bytes == bytes && v.label.as_deref() == Some(GAMES_LABEL) => Ok(()),
        _ => Err(verify_failed("the games drive doesn't read back as a complete exFAT")),
    }
}

fn round_up(n: u64, to: u64) -> u64 {
    n.div_ceil(to) * to
}

/// Reads until `buf` is full or the input ends.
fn read_full(r: &mut dyn Read, buf: &mut [u8]) -> std::io::Result<usize> {
    let mut n = 0;
    while n < buf.len() {
        match r.read(&mut buf[n..]) {
            Ok(0) => break,
            Ok(k) => n += k,
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
            Err(e) => return Err(e),
        }
    }
    Ok(n)
}

/// The compressed stream of a part: counted, hashed, with progress.
struct Counting<'a> {
    inner: Box<dyn Read + 'a>,
    hasher: Sha256,
    done: u64,
    total: u64,
    rep: Reporter,
    title: String,
    /// A read of the download itself failed (not the decoder).
    failed: bool,
}

impl Read for Counting<'_> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        let n = match self.inner.read(buf) {
            Ok(n) => n,
            Err(e) => {
                if e.kind() != std::io::ErrorKind::Interrupted {
                    self.failed = true;
                }
                return Err(e);
            }
        };
        self.hasher.update(&buf[..n]);
        self.done += n as u64;
        self.rep.progress_for(
            "Downloading and writing: {partition}",
            &self.title,
            self.done,
            self.total,
        );
        Ok(n)
    }
}

fn mismatch(message: String) -> anyhow::Error {
    EngineError::new(Code::HashMismatch, message)
        .hint("The download was damaged. Try again: it will be downloaded again from the start.")
        .into()
}

/// Writes one part from its compressed stream: decompresses it and writes
/// the ranges its bmap maps at `offset`, checking every range's sha256, the
/// whole image's and the compressed file's.
fn write_part(
    card: &mut Card,
    offset: u64,
    part: &Part,
    map: &Bmap,
    stream: Box<dyn Read + '_>,
    rep: &Reporter,
) -> Result<()> {
    let mut counted = Counting {
        inner: stream,
        hasher: Sha256::new(),
        done: 0,
        total: part.bytes,
        rep: rep.clone(),
        title: crate::cardplan::part_title(&part.name),
        failed: false,
    };
    let mut whole = Sha256::new();
    let mut ranges: Vec<Sha256> = map.ranges.iter().map(|_| Sha256::new()).collect();
    let mut pos = 0u64;
    let stopped: Option<std::io::Error> = {
        let mut dec = zstd::stream::read::Decoder::new(&mut counted)
            .context("starting to decompress a part")?;
        let mut buf = vec![0u8; BLOCK];
        let mut first = 0usize;
        loop {
            let n = match read_full(&mut dec, &mut buf) {
                Ok(0) => break None,
                Ok(n) => n,
                Err(e) => break Some(e),
            };
            let end = pos + n as u64;
            if end > part.image_bytes {
                return Err(mismatch(format!("{} is larger than the release lists", part.file)));
            }
            let chunk = &buf[..n];
            whole.update(chunk);
            while first < map.ranges.len() && map.ranges[first].end <= pos {
                first += 1;
            }
            let mut i = first;
            while i < map.ranges.len() && map.ranges[i].start < end {
                let r = &map.ranges[i];
                let (a, b) = (r.start.max(pos), r.end.min(end));
                if a < b {
                    let piece = &chunk[(a - pos) as usize..(b - pos) as usize];
                    ranges[i].update(piece);
                    let padded = round_up(piece.len() as u64, card.ss) as usize;
                    if padded == piece.len() {
                        card.write(offset + a, piece)?;
                    } else {
                        let mut p = piece.to_vec();
                        p.resize(padded, 0);
                        card.write(offset + a, &p)?;
                    }
                }
                i += 1;
            }
            pos = end;
        }
    };
    if let Some(e) = stopped {
        // The download broke off: another attempt may get it whole.
        if counted.failed {
            return Err(e).with_context(|| format!("downloading {}", part.file));
        }
        // The decoder refused the data. When the whole file came, it is
        // damaged (a retry from the same address won't help); when less
        // came, the download ended early.
        let rest = std::io::copy(&mut counted, &mut std::io::sink());
        if rest.is_ok() && counted.done >= part.bytes {
            return Err(mismatch(format!("{} isn't a valid zstd file: {e}", part.file)));
        }
        return Err(e).with_context(|| format!("downloading {}", part.file));
    }
    // The rest of the compressed file, so its hash covers all of it.
    std::io::copy(&mut counted, &mut std::io::sink())
        .with_context(|| format!("downloading {}", part.file))?;
    let got = hex::encode(counted.hasher.finalize());
    if counted.done != part.bytes || got != part.sha256 {
        return Err(mismatch(format!(
            "{} has {} bytes and sha256 {got}; the release lists {} bytes and {}",
            part.file, counted.done, part.bytes, part.sha256
        )));
    }
    let image = hex::encode(whole.finalize());
    if pos != part.image_bytes || image != part.image_sha256 {
        return Err(mismatch(format!(
            "{} decompresses to {pos} bytes with sha256 {image}, not what the release lists",
            part.file
        )));
    }
    for (r, h) in map.ranges.iter().zip(ranges) {
        if hex::encode(h.finalize()) != r.sha256 {
            return Err(mismatch(format!(
                "{}: the block range at {} doesn't match its bmap",
                part.file, r.start
            )));
        }
    }
    Ok(())
}

/// Downloads `part` and writes it: from the kept copy when there is one,
/// else streamed from each of its addresses in turn.
fn fetch_and_write(
    card: &mut Card,
    offset: u64,
    part: &Part,
    map: &Bmap,
    dl: &Downloads,
    rep: &Reporter,
) -> Result<()> {
    if dl.kept {
        let path = dl.cache.get(&part_artifact(part), rep)?;
        let f = std::fs::File::open(&path).with_context(|| format!("opening {}", path.display()))?;
        return write_part(card, offset, part, map, Box::new(f), rep);
    }
    let mut last: Option<anyhow::Error> = None;
    for url in &part.urls {
        for attempt in 1..=ATTEMPTS {
            let tried = fetch::open_stream(url, READ_TIMEOUT)
                .and_then(|s| write_part(card, offset, part, map, s, rep));
            let e = match tried {
                Ok(()) => return Ok(()),
                Err(e) => e,
            };
            let code = code_of(&e).0;
            // The card itself failed: no download fixes that.
            if !matches!(code, Code::Internal | Code::HashMismatch) {
                return Err(e);
            }
            rep.warn(format!("{url}: {e:#} (attempt {attempt} of {ATTEMPTS})"));
            let next_url = code == Code::HashMismatch || fetch::not_published(&e);
            last = Some(e);
            if next_url {
                break;
            }
        }
    }
    match last {
        Some(e) if code_of(&e).0 == Code::HashMismatch => Err(e),
        Some(e) => Err(EngineError::new(
            Code::DownloadFailed,
            format!("couldn't download {}: {e:#}", part.file),
        )
        .hint("Check the internet connection, then try again.")
        .into()),
        None => Err(EngineError::new(
            Code::DownloadFailed,
            format!("{} has no download address", part.file),
        )
        .hint("This Thimsy Linux release can't be used. Report it, then try again with the next release.")
        .into()),
    }
}

/// Reads back every range `map` maps at `offset` and checks its sha256.
fn verify_part(
    card: &mut Card,
    offset: u64,
    part: &Part,
    map: &Bmap,
    rep: &Reporter,
) -> Result<()> {
    let title = crate::cardplan::part_title(&part.name);
    let total = map.mapped_bytes();
    let mut done = 0u64;
    for r in &map.ranges {
        let mut h = Sha256::new();
        let mut at = r.start;
        while at < r.end {
            let len = (r.end - at).min(BLOCK as u64);
            let buf = card.read(offset + at, round_up(len, card.ss) as usize)?;
            h.update(&buf[..len as usize]);
            at += len;
            done += len;
            rep.progress_for("Checking {file}", &title, done, total);
        }
        if hex::encode(h.finalize()) != r.sha256 {
            return Err(verify_failed(format!(
                "{}: the block range at {} reads back wrong",
                part.file, r.start
            )));
        }
    }
    Ok(())
}

/// Downloads and parses a part's bmap.
fn bmap_of(part: &Part, dl: &Downloads, rep: &Reporter) -> Result<Bmap> {
    let b = &part.bmap;
    let path = dl.cache.get(&bmap_artifact(part), rep)?;
    let text = std::fs::read_to_string(path).with_context(|| format!("reading {}", b.file))?;
    let map = bmap::parse(&text).map_err(|e| bad_release(format!("{}: {e:#}", b.file)))?;
    if map.image_bytes != part.image_bytes {
        return Err(bad_release(format!(
            "{}'s bmap is for an image of another size",
            part.file
        )));
    }
    Ok(map)
}

/// Everything about a device's card that doesn't need the card.
struct Prepared<'a> {
    d: &'a Device,
    layout: &'a Layout,
    slots: Vec<(&'a str, u64, u64, &'a Part)>,
    packs: Vec<&'a Pack>,
    files: Vec<&'a Firmware>,
    info: Vec<u8>,
    info_offset: u64,
}

fn not_installable(d: &Device) -> anyhow::Error {
    EngineError::new(
        Code::BadInput,
        format!(
            "{} can't be installed yet: {}",
            d.name,
            d.reason_text().unwrap_or_default()
        ),
    )
    .into()
}

/// Checks the device (stage `check`) and fetches its firmware (stage
/// `fetch_firmware`), making the info partition's volume.
fn prepare<'a>(
    cards: &'a Cards,
    device: &str,
    packs: &[String],
    firmware: bool,
    dl: &Downloads,
    rep: &Reporter,
) -> Result<Prepared<'a>> {
    let d = cards.device(device)?;
    if !d.installable() {
        return Err(not_installable(d));
    }
    let layout = cards.layout_of(d).context("the device has no layout")?;
    let slots = cards.parts_of(d)?;
    let packs = cards.packs_of(d, packs)?;
    // A pack that doesn't fit is refused before anything is downloaded.
    if firmware {
        cards.check_packs_fit(d, &packs)?;
    }
    let files = cards.card_files(d, &packs);
    let (_, info) = layout.info_entry().context("the layout has no info entry")?;
    rep.stage("fetch_firmware", "Downloading the firmware");
    let data = if firmware {
        Some(fetch_firmware(cards, &files, dl, rep)?)
    } else {
        None
    };
    let volume = make_info(cards, d, layout, &packs, &files, data.as_ref())?;
    Ok(Prepared {
        d,
        layout,
        slots,
        packs,
        files,
        info: volume,
        info_offset: info.offset,
    })
}

/// Downloads every part's bmap and, with a kept copy, every part too (stage
/// `download`), before the card is touched: a slow or failed download then
/// never leaves a wiped card waiting. The bmaps, in the slots' order.
fn fetch_parts(p: &Prepared, dl: &Downloads, rep: &Reporter) -> Result<Vec<Bmap>> {
    let mut maps = Vec::new();
    for &(_, _, _, part) in &p.slots {
        maps.push(bmap_of(part, dl, rep)?);
    }
    if dl.kept {
        rep.stage("download", "Downloading");
        for &(_, _, _, part) in &p.slots {
            dl.cache.get(&part_artifact(part), rep)?;
        }
    }
    Ok(maps)
}

/// Keeping a copy in `dir` needs room for what isn't in its cache yet
/// (`not_enough_space` otherwise), as `card-plan`'s `space` says.
fn check_space(cards: &Cards, d: &Device, packs: &[String], dir: &Path) -> Result<()> {
    let need = crate::cardplan::keep_in_need(cards, d, packs, dir)?;
    match crate::disk::probe(dir) {
        Ok(p) if p.free >= need => Ok(()),
        Ok(p) => Err(crate::job::not_enough_space(dir, need, p.free)),
        Err(e) => Err(EngineError::new(
            Code::BadInput,
            format!("the free space in {} couldn't be checked: {e}", dir.display()),
        )
        .hint("The free space on this drive couldn't be checked. Choose another folder for the workspace.")
        .into()),
    }
}

/// The write plan, as text lines: every region in order, on a card of
/// `card_bytes` with `games`.
fn plan_lines(p: &Prepared, games: Games, keep: bool, card_bytes: u64) -> Vec<String> {
    let mut v = Vec::new();
    v.push(format!(
        "{:>12} {:>12}  protective MBR and primary GPT (written last)",
        0,
        gpt::primary_end(SECTOR)
    ));
    for (slot, offset, bytes, part) in &p.slots {
        v.push(format!(
            "{offset:>12} {bytes:>12}  {slot}: {} ({} bytes)",
            part.file, part.image_bytes
        ));
    }
    v.push(format!(
        "{:>12} {:>12}  {INFO}: {} firmware files ({} bytes){}",
        p.info_offset,
        p.info.len(),
        p.files.len(),
        p.files.iter().map(|f| f.bytes).sum::<u64>(),
        if games == Games::FirstStart {
            ""
        } else {
            ", typed Linux reserved"
        }
    ));
    let start = p.layout.games_start;
    match games {
        Games::Make(bytes) => v.push(format!(
            "{start:>12} {bytes:>12}  {GAMES_NAME}: the games drive, exFAT {GAMES_LABEL}, made now"
        )),
        Games::Keep(bytes) => v.push(format!(
            "{start:>12} {bytes:>12}  {GAMES_NAME}: the games drive, kept"
        )),
        Games::FirstStart => {}
    }
    let disk = match games {
        Games::FirstStart => p.layout.image_bytes,
        _ => card_bytes,
    };
    let backup = gpt::usable_end(disk, SECTOR);
    v.push(format!("{backup:>12} {:>12}  backup GPT", disk - backup));
    if games == Games::FirstStart {
        v.push(format!(
            "{start:>12} {:>12}  games drive ({})",
            "-",
            if keep {
                "kept, adopted at first start"
            } else {
                "made at first start"
            }
        ));
    }
    v
}

/// Builds the card's partition table (random GUIDs unless `pinned`) and
/// checks the one-volume rule. With a games entry (`games`), info is typed
/// Linux reserved and games is the entry vold mounts, as D60firstboot's
/// step 4 leaves a card.
fn table_for(
    d: &Device,
    layout: &Layout,
    pinned: bool,
    ss: u64,
    games: Games,
) -> Result<gpt::Table> {
    let card = d.card.as_ref().context("the device has no card")?;
    let pins = &card.pinned_guids;
    let bad = |e: anyhow::Error| bad_release(format!("{}'s partition table: {e:#}", d.id));
    let extra = games.bytes().map_or(0, |_| 1);
    let (disk, guids) = if pinned {
        // Only card-assemble pins GUIDs, and its image has no games drive.
        anyhow::ensure!(extra == 0, "a card with a games drive never has pinned GUIDs");
        let disk = Guid::parse(&pins.disk).map_err(bad)?;
        let mut v = Vec::new();
        for e in &layout.entries {
            let g = pins
                .entries
                .get(&e.name)
                .with_context(|| format!("no pinned GUID for {}", e.name))
                .and_then(|g| Guid::parse(g))
                .map_err(bad)?;
            v.push(g);
        }
        (disk, v)
    } else {
        let mut avoid = Vec::new();
        for g in std::iter::once(&pins.disk).chain(pins.entries.values()) {
            avoid.push(Guid::parse(g).map_err(bad)?);
        }
        gpt::random_guids(layout.entries.len() + extra, &avoid)?
    };
    let basic = Guid::parse(gpt::BASIC_DATA).expect("valid");
    let reserved = Guid::parse(gpt::LINUX_RESERVED).expect("valid");
    let mut guids = guids.into_iter();
    let mut entries = Vec::new();
    for e in &layout.entries {
        let mut type_guid = Guid::parse(&e.type_guid).map_err(bad)?;
        if extra > 0 && e.name == INFO && type_guid == basic {
            type_guid = reserved;
        }
        entries.push(gpt::Entry {
            name: e.name.clone(),
            type_guid,
            guid: guids.next().context("a GUID for every entry")?,
            first_lba: e.offset / ss,
            last_lba: (e.offset + e.bytes) / ss - 1,
        });
    }
    if let Some(bytes) = games.bytes() {
        entries.push(gpt::Entry {
            name: GAMES_NAME.into(),
            type_guid: basic,
            guid: guids.next().context("a GUID for every entry")?,
            first_lba: layout.games_start / ss,
            last_lba: (layout.games_start + bytes) / ss - 1,
        });
    }
    let table = gpt::Table {
        disk_guid: disk,
        entries,
    };
    let public = if extra > 0 { GAMES_NAME } else { INFO };
    gpt::check_vold(&table, public).map_err(bad)?;
    Ok(table)
}

/// Cards with sectors of another size than 512 bytes aren't written.
fn check_sector(ss: u64, what: &str) -> Result<()> {
    if ss == SECTOR {
        return Ok(());
    }
    Err(EngineError::new(
        Code::UnsupportedHost,
        format!("{what} has {ss}-byte sectors; cards are written with {SECTOR}-byte sectors only"),
    )
    .hint("This card can't be used for this device. Choose another card.")
    .into())
}

/// Writes every part (with its bmap in `maps`), verifies them, writes the
/// info volume, makes the games drive (`games`) and writes the partition
/// table, the first MiB last. With a games entry the table covers the
/// card's `card_bytes` (its backup GPT at the card's end); without one, the
/// image. Returns the table written.
#[allow(clippy::too_many_arguments)]
fn assemble_onto(
    card: &mut Card,
    p: &Prepared,
    maps: &[Bmap],
    dl: &Downloads,
    pinned: bool,
    verify: bool,
    games: Games,
    card_bytes: u64,
    rep: &Reporter,
) -> Result<gpt::Table> {
    let ss = card.ss;
    check_sector(ss, "the card")?;
    for &(slot, offset, _, _) in &p.slots {
        if offset < gpt::primary_end(ss) || offset % ss != 0 {
            return Err(EngineError::new(
                Code::UnsupportedHost,
                format!("{slot} at {offset} doesn't fit a card with {ss}-byte sectors"),
            )
            .hint("This card can't be used for this device. Choose another card.")
            .into());
        }
    }
    rep.stage("write", "Writing the card");
    for (&(_, offset, _, part), map) in p.slots.iter().zip(maps) {
        fetch_and_write(card, offset, part, map, dl, rep)?;
    }
    card.flush()?;
    if verify {
        rep.stage("verify", "Checking the card");
        for (&(_, offset, _, part), map) in p.slots.iter().zip(maps) {
            verify_part(card, offset, part, map, rep)?;
        }
    }
    rep.stage("firmware", "Adding the firmware");
    card.write_checked(p.info_offset, &p.info, "the info partition")?;
    rep.stage("finish", "Finishing the card");
    if let Games::Make(bytes) = games {
        make_games(card, p.layout.games_start, bytes)?;
    }
    let table = table_for(p.d, p.layout, pinned, ss, games)?;
    let first_entry = p.layout.entries.first().map_or(0, |e| e.offset);
    let raw_end = p
        .layout
        .regions
        .iter()
        .map(|r| r.offset + r.bytes)
        .filter(|&end| end <= first_entry)
        .max()
        .unwrap_or(0);
    let disk_bytes = match games {
        Games::FirstStart => p.layout.image_bytes,
        _ => card_bytes,
    };
    let spec = gpt::Spec {
        disk_bytes,
        sector: ss,
        raw_end,
    };
    let built = gpt::build(&table, &spec)
        .map_err(|e| bad_release(format!("{}'s partition table: {e:#}", p.d.id)))?;
    card.write_checked(built.backup_offset, &built.backup, "the backup partition table")?;
    card.finish_first_mib(&built.primary)?;
    Ok(table)
}

/// Writes zeros over `[offset, offset + len)` straight to the target.
fn zero(t: &mut dyn Target, offset: u64, len: u64) -> Result<()> {
    let zeros = vec![0u8; BLOCK];
    let mut at = offset;
    let end = util::add(offset, len)?;
    while at < end {
        let n = (end - at).min(BLOCK as u64) as usize;
        t.write_at(at, &zeros[..n]).map_err(write_failed)?;
        at += n as u64;
    }
    Ok(())
}

fn fake_capacity() -> anyhow::Error {
    EngineError::new(
        Code::DriveFakeCapacity,
        "the card doesn't keep what is written near its end: it holds less than it reports",
    )
    .hint("This card is smaller than it says, so it is likely counterfeit. Choose another card.")
    .into()
}

/// The capacity probe (plan 8.5 step 2): random blocks at the last MiB of
/// `[lo, hi)` and spread over it, flushed, read back and compared, then
/// zeroed. The card's first MiB must be zero when it starts (the wipe made
/// it so). A card that holds less than it says loses some blocks, or wraps
/// them around onto lower addresses: so the first MiB must still read zero
/// after the writes, and no block may show up where it would land if the
/// card dropped its high address bits (its address modulo each power of two
/// from 2 MiB up to it).
pub fn probe(t: &mut dyn Target, lo: u64, hi: u64) -> Result<()> {
    let mut at: Vec<u64> = Vec::new();
    let block = PROBE_BLOCK as u64;
    if hi >= lo + MIB {
        at.push((hi - MIB) / MIB * MIB);
    }
    for i in 1..PROBE_SPREAD {
        let o = (lo + (hi - lo) / PROBE_SPREAD * i) / MIB * MIB;
        if o >= lo && o + block <= hi && !at.contains(&o) {
            at.push(o);
        }
    }
    at.sort();
    let mut blocks = Vec::new();
    for &o in &at {
        let mut b = vec![0u8; PROBE_BLOCK];
        gpt::fill_random(&mut b)?;
        t.write_at(o, &b).map_err(write_failed)?;
        blocks.push(b);
    }
    t.flush().map_err(write_failed)?;
    for (&o, b) in at.iter().zip(&blocks) {
        let mut back = vec![0u8; PROBE_BLOCK];
        // A read that fails is the card failing (verify_failed); only data
        // that doesn't come back says it holds less than it reports.
        t.read_at(o, &mut back).map_err(read_failed)?;
        if &back != b {
            return Err(fake_capacity());
        }
    }
    let mut first = vec![0u8; HOLD as usize];
    t.read_at(0, &mut first).map_err(read_failed)?;
    if first.iter().any(|&x| x != 0) {
        return Err(fake_capacity());
    }
    for (&o, b) in at.iter().zip(&blocks) {
        let mut size = 2 * MIB;
        while size <= o {
            let w = o % size;
            // Below HOLD the first MiB's check covers it; at a probe block,
            // its own read back does.
            if w >= HOLD && w + block <= t.size() && !at.contains(&w) {
                let mut back = vec![0u8; PROBE_BLOCK];
                t.read_at(w, &mut back).map_err(read_failed)?;
                if &back == b {
                    return Err(fake_capacity());
                }
            }
            let Some(next) = size.checked_mul(2) else {
                break;
            };
            size = next;
        }
    }
    for &o in &at {
        zero(t, o, block)?;
    }
    t.flush().map_err(write_failed)
}

/// Whether a complete exFAT starts at `at`: its boot sector, and the
/// allocation bitmap and up-case table in the first cluster of its root
/// folder (what D60firstboot checks before it adopts a games drive).
pub fn exfat_complete(t: &mut dyn Target, at: u64) -> Result<bool> {
    Ok(exfat_volume(t, at)?.is_some())
}

/// A complete exFAT, as [`exfat_volume`] reads it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Exfat {
    /// The volume's size, from its boot sector.
    pub bytes: u64,
    /// Its label, when it has one.
    pub label: Option<String>,
}

/// The complete exFAT that starts at `at` ([`exfat_complete`]'s rules),
/// with its size and label; None when there is none.
pub fn exfat_volume(t: &mut dyn Target, at: u64) -> Result<Option<Exfat>> {
    let ss = t.sector_bytes();
    if ss < 512 || at.checked_add(ss).is_none_or(|end| end > t.size()) {
        return Ok(None);
    }
    let mut bs = vec![0u8; ss as usize];
    t.read_at(at, &mut bs).map_err(read_failed)?;
    if &bs[3..11] != b"EXFAT   " || bs[510] != 0x55 || bs[511] != 0xAA {
        return Ok(None);
    }
    let (bps, spc) = (bs[108] as u32, bs[109] as u32);
    if !(9..=12).contains(&bps) || bps + spc > 25 {
        return Ok(None);
    }
    let heap = util::u32_at(&bs, 88) as u64;
    let root = util::u32_at(&bs, 96) as u64;
    if root < 2 {
        return Ok(None);
    }
    let cluster = 1u64 << (bps + spc);
    let Some(off) = (heap << bps)
        .checked_add((root - 2).saturating_mul(cluster))
        .and_then(|o| o.checked_add(at))
    else {
        return Ok(None);
    };
    let len = round_up(cluster.min(64 << 10), ss);
    if off % ss != 0 || off.saturating_add(len) > t.size() {
        return Ok(None);
    }
    let mut dir = vec![0u8; len as usize];
    t.read_at(off, &mut dir).map_err(read_failed)?;
    let (mut bitmap, mut upcase, mut label) = (false, false, None);
    for e in dir.chunks_exact(32) {
        match e[0] {
            0x00 => break,
            0x81 => bitmap = true,
            0x82 => upcase = true,
            // The volume label: up to 11 UTF-16 characters.
            0x83 => {
                let n = (e[1] as usize).min(11);
                let units: Vec<u16> = (0..n).map(|i| util::u16_at(e, 2 + 2 * i)).collect();
                label = Some(String::from_utf16_lossy(&units)).filter(|l| !l.is_empty());
            }
            _ => {}
        }
    }
    if !(bitmap && upcase) {
        return Ok(None);
    }
    let length = util::u64_at(&bs, 72);
    Ok(Some(Exfat {
        bytes: length.saturating_mul(1u64 << bps),
        label,
    }))
}

/// Held while a card is written: a lock named by the drive's path (not its
/// fingerprint, which the wipe changes), so two runs can't write one card,
/// whatever workspace each uses.
pub(crate) struct DriveLock {
    _file: std::fs::File,
}

/// This user's state folder on `os` (`std::env::consts::OS`), from the
/// environment `env` reads: `%LOCALAPPDATA%\Thimsy Installer`,
/// `~/Library/Application Support/Thimsy Installer`, or
/// `$XDG_STATE_HOME/thimsy-installer` (`~/.local/state/thimsy-installer`).
pub fn state_dir(
    os: &str,
    env: &dyn Fn(&str) -> Option<std::ffi::OsString>,
) -> Option<PathBuf> {
    let var = |k: &str| env(k).filter(|v| !v.is_empty()).map(PathBuf::from);
    match os {
        "windows" => var("LOCALAPPDATA").map(|d| d.join("Thimsy Installer")),
        "macos" => var("HOME").map(|h| {
            h.join("Library")
                .join("Application Support")
                .join("Thimsy Installer")
        }),
        _ => var("XDG_STATE_HOME")
            .filter(|d| d.is_absolute())
            .map(|d| d.join("thimsy-installer"))
            .or_else(|| {
                var("HOME").map(|h| h.join(".local").join("state").join("thimsy-installer"))
            }),
    }
}

/// Where drive locks are kept: `locks` in this user's state folder (the
/// temporary folder when there is none), so one user's lock file never
/// stands in another user's way. Unit tests use a folder of their own
/// process.
fn lock_dir() -> PathBuf {
    if cfg!(test) {
        return std::env::temp_dir().join(format!("thimsy-test-locks-{}", std::process::id()));
    }
    state_dir(std::env::consts::OS, &|k| std::env::var_os(k))
        .map(|d| d.join("locks"))
        .unwrap_or_else(|| std::env::temp_dir().join("thimsy-installer-locks"))
}

pub(crate) fn lock_drive(path: &str) -> Result<DriveLock> {
    let dir = lock_dir();
    std::fs::create_dir_all(&dir).with_context(|| format!("creating {}", dir.display()))?;
    let name = format!("card-{}.lock", &util::sha256_hex(path.as_bytes())[..16]);
    let lock = dir.join(name);
    let file = std::fs::OpenOptions::new()
        .create(true)
        .truncate(false)
        .read(true)
        .write(true)
        .open(&lock)
        .with_context(|| format!("opening {}", lock.display()))?;
    match fs4::FileExt::try_lock(&file) {
        Ok(()) => Ok(DriveLock { _file: file }),
        Err(fs4::TryLockError::WouldBlock) => Err(EngineError::new(
            Code::Busy,
            format!("another Thimsy Installer task is writing {path}"),
        )
        .hint("Another Thimsy Installer task is writing this card. Wait for it to finish.")
        .into()),
        Err(fs4::TryLockError::Error(e)) => {
            Err(e).with_context(|| format!("locking {}", lock.display()))
        }
    }
}

/// `e` with `drive_after`, the card as the engine left it; its code and hint
/// are kept.
fn attach_after(e: anyhow::Error, after: &Value) -> anyhow::Error {
    let (code, hint) = code_of(&e);
    let message = e
        .chain()
        .map(|c| c.to_string())
        .collect::<Vec<_>>()
        .join(": ");
    EngineError {
        code,
        message,
        hint,
        drive_after: Some(after.clone()),
    }
    .into()
}

/// Step 4: zeroes the old partition tables (the first MiB, and the old
/// backup GPT when it lies past every partition) and, unless the games drive
/// is kept, the card's last MiB and the first MiB at `games_start`; then
/// flushes. From its first write the card has no partition table.
fn wipe(
    t: &mut dyn Target,
    old: Option<&gpt::Found>,
    keep: bool,
    games_start: u64,
    rep: &Reporter,
) -> Result<()> {
    let ss = t.sector_bytes();
    let size = t.size();
    zero(t, 0, HOLD)?;
    if let Some(f) = old {
        if let Some((a, b)) = f.backup_range(ss, size) {
            let clear = f
                .table
                .entries
                .iter()
                .filter(|e| !e.type_guid.is_nil())
                .all(|e| (e.last_lba + 1) * ss <= a);
            if clear {
                zero(t, a, b - a)?;
            } else {
                rep.warn("the old backup partition table overlaps a partition: left as it is");
            }
        }
    }
    if !keep {
        if size >= 2 * HOLD {
            zero(t, size - HOLD, HOLD)?;
        }
        if games_start + HOLD <= size {
            zero(t, games_start, HOLD)?;
        }
    }
    t.flush().map_err(write_failed)
}

/// The drive the user confirmed, from a fresh listing, checked against the
/// confirmation and the card's needs (stage `check`).
fn confirmed_drive(
    host: &dyn DriveHost,
    opts: &WriteOptions,
    needs: Needs,
) -> Result<(RawDisk, drives::Drive)> {
    let disks = host.disks()?;
    let Some(raw) = disks.iter().find(|r| r.path == opts.drive).cloned() else {
        return Err(changed(format!("{} isn't connected", opts.drive)));
    };
    let Some(drive) = drives::describe(host, &raw, &disks, Some(needs)) else {
        return Err(changed(format!(
            "{} isn't a drive Thimsy Installer writes cards to",
            opts.drive
        )));
    };
    if drive.fingerprint != opts.fingerprint {
        return Err(changed(format!(
            "{} isn't the card that was chosen (it was changed or swapped)",
            opts.drive
        )));
    }
    match drive.refused {
        Some("read_only") => return Err(protected(&opts.drive)),
        Some("no_card") => return Err(changed(format!("{} has no card in it", opts.drive))),
        Some("not_responding") => {
            return Err(changed(format!("{} isn't answering", opts.drive)))
        }
        Some("system") => {
            return Err(EngineError::new(
                Code::BadInput,
                format!("{} holds this computer's running system", opts.drive),
            )
            .hint("This card is running your computer's system. Choose another card.")
            .into())
        }
        Some(_) => {
            return Err(EngineError::new(
                Code::DriveTooSmall,
                format!(
                    "{} holds {} bytes; this device's card needs {}",
                    opts.drive, raw.bytes, needs.min_bytes
                ),
            )
            .hint("This card is too small for this device. Choose a larger card.")
            .into())
        }
        None => {}
    }
    check_sector(raw.sector_bytes as u64, &opts.drive)?;
    // The app asks a typed drive's size before it writes; the engine checks
    // that it did (a dry run writes nothing, so it needs none).
    if drive.confirm == "typed" && !opts.dry_run {
        let gb = drives::whole_gb(raw.bytes);
        if opts.confirm_size != Some(gb) {
            return Err(EngineError::new(
                Code::BadInput,
                format!(
                    "{} needs its size typed to confirm ({}): pass --confirm-size {gb}",
                    opts.drive,
                    drive.confirm_reason.unwrap_or("typed")
                ),
            )
            .into());
        }
    }
    match (drive.library.is_some(), opts.library) {
        (true, LibraryChoice::Unset) => {
            return Err(EngineError::new(
                Code::BadInput,
                "the card has a games drive: choose --keep-library or --erase-library",
            )
            .into())
        }
        (false, LibraryChoice::Keep) => {
            return Err(EngineError::new(
                Code::BadInput,
                "the card has no games drive to keep (--keep-library)",
            )
            .into())
        }
        _ => {}
    }
    Ok((raw, drive))
}

fn needs_of(cards: &Cards, d: &Device) -> Result<Needs> {
    let card = d.card.as_ref().context("the device has no card")?;
    let layout = cards.layout_of(d).context("the device has no layout")?;
    Ok(Needs {
        min_bytes: card.min_bytes,
        games_start: layout.games_start,
    })
}

/// The card write job (`card-write`): returns its `result` line.
pub fn write(
    cards: &Cards,
    opts: &WriteOptions,
    host: &dyn DriveHost,
    rep: &Reporter,
) -> Result<Value> {
    rep.stage("check", "Checking");
    let d = cards.device(&opts.device)?;
    if !d.installable() {
        return Err(not_installable(d));
    }
    let needs = needs_of(cards, d)?;
    // An unknown pack, or one that doesn't fit, before the drive is looked at.
    cards.check_packs_fit(d, &cards.packs_of(d, &opts.packs)?)?;
    let (raw, drive) = confirmed_drive(host, opts, needs)?;
    let keep = opts.library == LibraryChoice::Keep;
    let library = match (drive.library.is_some(), keep) {
        (true, true) => "kept",
        (true, false) => "erased",
        (false, _) => "none",
    };
    // With a kept copy the workspace is locked, on a dry run too (its
    // firmware goes into the workspace's cache). A real run also locks the
    // drive.
    let _workspace = opts
        .keep_in
        .as_deref()
        .map(crate::job::lock_workspace)
        .transpose()?;
    let _drive = if opts.dry_run {
        None
    } else {
        Some(lock_drive(&opts.drive)?)
    };
    let dl = Downloads::new(opts.keep_in.as_deref())?;
    if let Some(dir) = &opts.keep_in {
        check_space(cards, d, &opts.packs, dir)?;
    }
    let p = prepare(cards, &opts.device, &opts.packs, true, &dl, rep)?;
    // The games drive as the listing shows the card; a real run decides
    // again from the open card.
    let listed = games_plan(
        p.layout,
        raw.bytes,
        keep.then(|| drive.library.as_ref().map_or(0, |l| l.bytes)),
    );
    let plan = plan_lines(&p, listed, keep, raw.bytes);
    let packs: Vec<&str> = p.packs.iter().map(|x| x.id.as_str()).collect();
    let firmware_bytes: u64 = p.files.iter().map(|f| f.bytes).sum();
    let base = json!({"type": "result", "ok": true, "device": d.id, "drive": opts.drive,
        "release": cards.release, "parts": p.slots.len(), "firmware_files": p.files.len(),
        "firmware_bytes": firmware_bytes, "library": library, "kept": opts.keep_in,
        "plan": plan, "packs": packs, "games_drive": listed.as_str()});
    if opts.dry_run {
        let mut v = base;
        v["dry_run"] = json!(true);
        v["disk_guid"] = Value::Null;
        v["verified"] = json!(false);
        v["ejected"] = json!(false);
        v["drive_after"] = Value::Null;
        let ready = keep || matches!(listed, Games::Make(_));
        v["guides"] = crate::cardplan::guides(d, true, ready);
        return Ok(v);
    }
    let maps = fetch_parts(&p, &dl, rep)?;

    rep.stage("unmount", "Getting the card ready");
    rep.stage("elevate", "Asking for permission");
    let mut target = host.open(&raw, rep)?;
    let t: &mut dyn Target = target.as_mut();
    if t.read_only() {
        return Err(protected(&opts.drive));
    }
    let ss = t.sector_bytes();
    check_sector(ss, &opts.drive)?;
    let size = t.size();
    // The fingerprint again, from the open handle.
    let now = RawDisk {
        bytes: size,
        sector_bytes: ss as u32,
        ..raw.clone()
    };
    let table = gpt::summary(&mut |o, b| t.read_at(o, b), ss, size).map_err(read_failed)?;
    if drives::fingerprint(&now, &table) != opts.fingerprint {
        return Err(changed(format!("{} changed after it was chosen", opts.drive)));
    }
    let old = gpt::read(&mut |o, b| t.read_at(o, b), ss, size).map_err(read_failed)?;
    let kept = if keep {
        // The games drive is an entry at the games start, or, on a card with
        // no table at all (a keep run that failed or was stopped), the
        // exFAT that is still there.
        let at_games = match &old {
            Some(f) => f
                .table
                .entries
                .iter()
                .any(|e| !e.type_guid.is_nil() && e.first_lba * ss == needs.games_start),
            None => table.id.is_empty(),
        };
        let volume = if at_games {
            exfat_volume(t, needs.games_start)?
        } else {
            None
        };
        let Some(volume) = volume else {
            return Err(EngineError::new(
                Code::DriveChanged,
                "the games drive on this card is not complete",
            )
            .hint("The games drive on this card is not complete. Choose Erase everything, or use another card.")
            .into());
        };
        Some(volume.bytes)
    } else {
        None
    };
    let games = games_plan(p.layout, size, kept);
    if let (Games::FirstStart, Some(bytes)) = (games, kept) {
        // Only a kept exFAT past the card's last usable sector is the
        // card's doing; any other reason is the layout's.
        let start = p.layout.games_start;
        let end = gpt::usable_end(size, SECTOR);
        let fits = start.checked_add(bytes).is_some_and(|e| e <= end);
        let why = if fits {
            "the kept games drive gets no entry in the new table: the device adopts it at its first start"
        } else {
            "the kept games drive reaches the card's last sectors: the device adopts it at its first start"
        };
        rep.warn(why);
    }

    rep.stage("probe", "Checking the card's real size");
    // How the card is left from its first write on: no partition table. Every
    // error from here carries it, the wipe's own included, since the first
    // MiB may already be zero.
    let drive_after = |table: &gpt::Summary| {
        json!({"path": raw.path, "serial": raw.serial, "bytes": size,
            "fingerprint": drives::fingerprint(&now, table)})
    };
    let after = drive_after(&gpt::Summary::default());
    let with_after = |e: anyhow::Error| attach_after(e, &after);
    wipe(t, old.as_ref(), keep, needs.games_start, rep).map_err(with_after)?;
    let wiped = gpt::summary(&mut |o, b| t.read_at(o, b), ss, size)
        .map_err(read_failed)
        .map_err(with_after)?;
    if wiped != gpt::Summary::default() {
        let e = verify_failed(format!(
            "{} still has a partition table after it was wiped",
            opts.drive
        ));
        return Err(attach_after(e, &drive_after(&wiped)));
    }
    let hi = if keep { p.layout.image_bytes } else { size };
    probe(t, HOLD, hi).map_err(with_after)?;
    let mut card = Card::new(t);
    let written = assemble_onto(&mut card, &p, &maps, &dl, false, opts.verify, games, size, rep)
        .map_err(with_after)?;
    drop(card);
    // The card as it is now: the table just written (its first MiB was read
    // back and checked).
    let finished = drive_after(&gpt::Summary::of(&written, ss));

    rep.stage("eject", "Ejecting the card");
    let ejected = match target.eject() {
        Ok(()) => true,
        Err(e) => {
            rep.warn(format!("the card couldn't be ejected: {e:#}"));
            false
        }
    };
    drop(target);
    let mut v = base;
    v["dry_run"] = json!(false);
    v["disk_guid"] = json!(written.disk_guid.to_string());
    v["verified"] = json!(opts.verify);
    v["ejected"] = json!(ejected);
    v["drive_after"] = finished;
    v["plan"] = json!(plan_lines(&p, games, keep, size));
    v["games_drive"] = json!(games.as_str());
    let ready = keep || matches!(games, Games::Make(_));
    v["guides"] = crate::cardplan::guides(d, ejected, ready);
    Ok(v)
}

/// Whether `p` is in Windows' device namespace (`\\.\` or `\\?\`, either
/// slash): a disk, not a file.
pub(crate) fn device_namespace(p: &Path) -> bool {
    let s = p.to_string_lossy().replace('/', "\\");
    s.starts_with("\\\\.\\") || s.starts_with("\\\\?\\")
}

/// `card-assemble`: the same assembler into a regular file. Returns its
/// `result` line, with the file's size and sha256.
pub fn assemble(cards: &Cards, opts: &AssembleOptions, rep: &Reporter) -> Result<Value> {
    rep.stage("check", "Checking");
    // A new file or a regular one, never a device or a link to one.
    let refuse = |why: String| -> anyhow::Error {
        EngineError::new(Code::BadInput, format!("{}: {why}", opts.out.display())).into()
    };
    if cfg!(windows) && device_namespace(&opts.out) {
        return Err(refuse("a device path, not a file".into()));
    }
    match std::fs::symlink_metadata(&opts.out) {
        Ok(m) if m.is_file() => {}
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
        Ok(_) => return Err(refuse("it exists and isn't a regular file".into())),
        Err(e) => return Err(refuse(format!("it can't be checked ({e})"))),
    }
    let d = cards.device(&opts.device)?;
    if !d.installable() {
        return Err(not_installable(d));
    }
    let dl = Downloads::new(None)?;
    let p = prepare(cards, &opts.device, &[], opts.firmware, &dl, rep)?;
    let maps = fetch_parts(&p, &dl, rep)?;
    let mut target = drives::FileTarget::create(&opts.out, p.layout.image_bytes)?;
    let mut card = Card::new(&mut target);
    let image = p.layout.image_bytes;
    let disk = assemble_onto(
        &mut card,
        &p,
        &maps,
        &dl,
        opts.pinned_guids,
        true,
        Games::FirstStart,
        image,
        rep,
    )?
    .disk_guid;
    drop(card);
    drop(target);
    let sha = util::sha256_file(&opts.out, |done, total| {
        rep.progress_for("Checking {file}", "image", done, total)
    })?;
    let firmware_files = if opts.firmware { p.files.len() } else { 0 };
    Ok(json!({"type": "result", "ok": true, "device": d.id, "out": opts.out,
        "bytes": p.layout.image_bytes, "sha256": sha, "disk_guid": disk.to_string(),
        "pinned_guids": opts.pinned_guids, "firmware_files": firmware_files}))
}
