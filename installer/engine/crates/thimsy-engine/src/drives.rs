//! The drives a Thimsy Linux card can be written to: which ones are offered,
//! how each is described, the fingerprint the user's confirmation is bound
//! to, and the handle the card writer writes through (plan 8.5,
//! linux-cfw-flow 5.2).
//!
//! The rules are applied here, never in the app: system, virtual and
//! internal disks (every SATA, ATA, NVMe, SAS, SCSI, RAID or PCIe disk among
//! them) are never listed (not even with "Show all"); read-only and
//! too-small drives are listed but refused; USB disks, drives on other buses,
//! drives over 512 GB and drives with NTFS, APFS, HFS+, ext4 or BitLocker
//! volumes need a typed confirmation.
//!
//! A Thimsy games drive is reported (with a device) when a partition at the
//! device's games start is exFAT, and also on a disk with no partition
//! table when a complete exFAT starts there: a keep-mode write that failed
//! or was stopped leaves the card so (it writes nothing at the games start),
//! and the retry keeps it.
//!
//! What each host reports about its disks ([`RawDisk`]) comes from the
//! host's own drive layer. This version has none yet for Windows, macOS or
//! Linux (the elevated broker, `authopen` with the mount veto, UDisks2:
//! linux-cfw-flow 5.4 and 5.6), so on a real host listing and writing fail
//! with `unsupported_host`. Test builds read fake drives backed by regular
//! files instead (`THIMSY_TEST_DRIVES`, under the `test-hooks` feature, and
//! per-thread hooks in unit tests).

use crate::error::{Code, EngineError};
use crate::events::Reporter;
use anyhow::{Context, Result};
use serde::{Deserialize, Serialize};
use std::fs::{File, OpenOptions};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

/// Drives above this need the typed confirmation (plan 8.5's guess).
pub const LARGE_BYTES: u64 = 512_000_000_000;
/// Filesystems whose presence needs the typed confirmation.
pub const FOREIGN_FILESYSTEMS: [&str; 6] =
    ["ntfs", "apfs", "hfs+", "hfsplus", "ext4", "bitlocker"];

/// The bus a disk is on, as its host reports it.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Bus {
    Sd,
    Mmc,
    Usb,
    Sata,
    Ata,
    Nvme,
    Sas,
    Scsi,
    Raid,
    Pcie,
    Thunderbolt,
    Firewire,
    Virtual,
    Other,
}

impl Bus {
    pub fn as_str(self) -> &'static str {
        match self {
            Bus::Sd => "sd",
            Bus::Mmc => "mmc",
            Bus::Usb => "usb",
            Bus::Sata => "sata",
            Bus::Ata => "ata",
            Bus::Nvme => "nvme",
            Bus::Sas => "sas",
            Bus::Scsi => "scsi",
            Bus::Raid => "raid",
            Bus::Pcie => "pcie",
            Bus::Thunderbolt => "thunderbolt",
            Bus::Firewire => "firewire",
            Bus::Virtual => "virtual",
            Bus::Other => "other",
        }
    }
}

/// A partition the host reports on a disk.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct RawPartition {
    pub offset: u64,
    pub bytes: u64,
    #[serde(default)]
    pub filesystem: Option<String>,
    #[serde(default)]
    pub label: Option<String>,
}

/// What a host reports about one whole disk.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct RawDisk {
    /// `\\.\PhysicalDrive3`, `/dev/disk4`, `/dev/sdb`.
    pub path: String,
    /// The bus the disk itself is on: a USB card reader or disk is `usb`
    /// even where the host's driver stack calls it SCSI.
    pub bus: Bus,
    #[serde(default)]
    pub vendor: String,
    #[serde(default)]
    pub model: String,
    #[serde(default)]
    pub serial: String,
    pub bytes: u64,
    #[serde(default = "default_sector")]
    pub sector_bytes: u32,
    #[serde(default)]
    pub read_only: bool,
    /// The medium can be taken out (a card in a reader, a USB stick).
    #[serde(default)]
    pub removable_media: bool,
    /// The device can be plugged in and out (USB, a hot-plug port).
    #[serde(default)]
    pub hotplug: bool,
    /// The host says it is a card reader (its slot, or a USB reader).
    #[serde(default)]
    pub card_reader: bool,
    /// Holds the running system, its boot files, swap or a page file.
    #[serde(default)]
    pub system: bool,
    /// A disk image, VHD, loop device or storage pool.
    #[serde(default)]
    pub virtual_disk: bool,
    /// The partition table's id, by [`crate::gpt::Summary`]'s rules:
    /// `gpt:<disk GUID, upper case>`, `mbr:<signature, %08x>` (primary
    /// records only), or empty (none, a superfloppy included). It and the
    /// partitions' offsets must be what `gpt::summary` reads from the disk,
    /// or the fingerprint the writer computes from its handle won't match.
    #[serde(default)]
    pub table_id: String,
    /// The partitions, in the same order and with the same starts as
    /// `gpt::summary` gives them.
    #[serde(default)]
    pub partitions: Vec<RawPartition>,
    #[serde(default)]
    pub mounted: Vec<String>,
    /// Test hooks only: the regular file that stands in for the disk.
    #[serde(default)]
    pub file: Option<PathBuf>,
}

fn default_sector() -> u32 {
    512
}

/// A games drive found on a disk at the device's games start.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Library {
    pub offset: u64,
    pub bytes: u64,
    pub label: Option<String>,
}

/// A drive as the `drives` command lists it.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Drive {
    pub id: String,
    pub path: String,
    /// `card`, `usb_flash`, `usb_disk` or `other`.
    pub kind: &'static str,
    pub bus: &'static str,
    pub vendor: String,
    pub model: String,
    pub serial: String,
    pub bytes: u64,
    pub sector_bytes: u32,
    pub read_only: bool,
    pub labels: Vec<String>,
    pub filesystems: Vec<String>,
    pub mounted: Vec<String>,
    pub partitions: Vec<RawPartition>,
    pub library: Option<Library>,
    /// `plain` or `typed`.
    pub confirm: &'static str,
    /// `usb_disk`, `other_bus`, `large` or `filesystems`, when typed.
    pub confirm_reason: Option<&'static str>,
    /// `read_only` or `too_small`.
    pub refused: Option<&'static str>,
    pub fingerprint: String,
}

/// A drive's size in whole GB (10^9 bytes, rounded), as the typed
/// confirmation asks for it ("1000").
pub fn whole_gb(bytes: u64) -> u64 {
    bytes.saturating_add(500_000_000) / 1_000_000_000
}

/// What a device's card needs of a drive: its smallest size and where its
/// games drive starts.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Needs {
    pub min_bytes: u64,
    pub games_start: u64,
}

/// The fingerprint a confirmation is bound to (plan 8.5): sha256 over the
/// path, bus, vendor, model, serial, size, sector size, the partition
/// table's id and the partitions' offsets, one `key=value` line each.
pub fn fingerprint(raw: &RawDisk, table: &crate::gpt::Summary) -> String {
    let offsets: Vec<String> = table.offsets.iter().map(u64::to_string).collect();
    let text = format!(
        "path={}\nbus={}\nvendor={}\nmodel={}\nserial={}\nbytes={}\nsector={}\ntable={}\noffsets={}\n",
        raw.path,
        raw.bus.as_str(),
        raw.vendor,
        raw.model,
        raw.serial,
        raw.bytes,
        raw.sector_bytes,
        table.id,
        offsets.join(",")
    );
    crate::util::sha256_hex(text.as_bytes())
}

/// The table [`fingerprint`] reads from what the host reported.
pub fn reported_table(raw: &RawDisk) -> crate::gpt::Summary {
    crate::gpt::Summary {
        id: raw.table_id.clone(),
        offsets: raw.partitions.iter().map(|p| p.offset).collect(),
    }
}

/// Whether the disk is the computer's own: any disk on SATA, ATA, NVMe, SAS,
/// SCSI, RAID or PCIe, whatever its flags say (Windows reports the internal
/// disks on SATA ports with hot-plug turned on as hot-pluggable), and a disk
/// on any other bus but SD or MMC with neither removable media nor a
/// hot-plug device. An internal SD or MMC slot is a card reader, not an
/// internal disk. This leaves eSATA and Thunderbolt NVMe enclosures out too:
/// they report the same buses as internal disks.
pub fn internal(raw: &RawDisk) -> bool {
    match raw.bus {
        Bus::Sata | Bus::Ata | Bus::Nvme | Bus::Sas | Bus::Scsi | Bus::Raid | Bus::Pcie => true,
        Bus::Sd | Bus::Mmc => false,
        _ => !raw.removable_media && !raw.hotplug,
    }
}

/// The drive as listed, or None when it is never listed: a system,
/// virtual or internal disk, or (without `all`) a drive on another bus.
pub fn classify(raw: &RawDisk, all: bool, needs: Option<Needs>) -> Option<Drive> {
    if raw.system || raw.virtual_disk || raw.bus == Bus::Virtual || internal(raw) {
        return None;
    }
    let kind = match raw.bus {
        Bus::Sd | Bus::Mmc => "card",
        Bus::Usb if raw.removable_media && raw.card_reader => "card",
        Bus::Usb if raw.removable_media => "usb_flash",
        Bus::Usb => "usb_disk",
        _ => "other",
    };
    if kind == "other" && !all {
        return None;
    }
    let filesystems: Vec<String> = {
        let mut v: Vec<String> = raw
            .partitions
            .iter()
            .filter_map(|p| p.filesystem.as_ref().map(|f| f.to_ascii_lowercase()))
            .collect();
        v.sort();
        v.dedup();
        v
    };
    let labels: Vec<String> = raw
        .partitions
        .iter()
        .filter_map(|p| p.label.clone())
        .filter(|l| !l.is_empty())
        .collect();
    let confirm_reason = if kind == "usb_disk" {
        Some("usb_disk")
    } else if kind == "other" {
        Some("other_bus")
    } else if raw.bytes > LARGE_BYTES {
        Some("large")
    } else if filesystems
        .iter()
        .any(|f| FOREIGN_FILESYSTEMS.contains(&f.as_str()))
    {
        Some("filesystems")
    } else {
        None
    };
    let refused = if raw.read_only {
        Some("read_only")
    } else if needs.is_some_and(|n| raw.bytes < n.min_bytes) {
        Some("too_small")
    } else {
        None
    };
    let library = needs.and_then(|n| {
        raw.partitions
            .iter()
            .find(|p| {
                p.offset == n.games_start
                    && p.filesystem
                        .as_deref()
                        .is_some_and(|f| f.eq_ignore_ascii_case("exfat"))
            })
            .map(|p| Library {
                offset: p.offset,
                bytes: p.bytes,
                label: p.label.clone(),
            })
    });
    Some(Drive {
        id: crate::util::sha256_hex(raw.path.as_bytes())[..16].to_string(),
        path: raw.path.clone(),
        kind,
        bus: raw.bus.as_str(),
        vendor: raw.vendor.clone(),
        model: raw.model.clone(),
        serial: raw.serial.clone(),
        bytes: raw.bytes,
        sector_bytes: raw.sector_bytes,
        read_only: raw.read_only,
        labels,
        filesystems,
        mounted: raw.mounted.clone(),
        partitions: raw.partitions.clone(),
        library,
        confirm: if confirm_reason.is_some() {
            "typed"
        } else {
            "plain"
        },
        confirm_reason,
        refused,
        fingerprint: fingerprint(raw, &reported_table(raw)),
    })
}

/// The games drive a disk read through `t` holds at `games_start` when it
/// has no partition table: a complete exFAT there
/// ([`crate::cardwrite::exfat_volume`]). None when there is none or it
/// can't be read.
pub fn library_in(t: &mut dyn Target, games_start: u64) -> Option<Library> {
    match crate::cardwrite::exfat_volume(t, games_start) {
        Ok(Some(v)) => Some(Library {
            offset: games_start,
            bytes: v.bytes,
            label: v.label,
        }),
        _ => None,
    }
}

/// [`classify`], and for a disk with no partition table (with `needs`) the
/// games drive the host finds at the games start
/// ([`DriveHost::library_without_table`]).
pub fn describe(
    host: &dyn DriveHost,
    raw: &RawDisk,
    all: bool,
    needs: Option<Needs>,
) -> Option<Drive> {
    let mut d = classify(raw, all, needs)?;
    if let Some(n) = needs {
        if d.library.is_none() && raw.table_id.is_empty() {
            d.library = host.library_without_table(raw, n.games_start);
        }
    }
    Some(d)
}

/// The drives to offer, sorted by path.
pub fn list(host: &dyn DriveHost, all: bool, needs: Option<Needs>) -> Result<Vec<Drive>> {
    let mut out: Vec<Drive> = host
        .disks()?
        .iter()
        .filter_map(|r| describe(host, r, all, needs))
        .collect();
    out.sort_by(|a, b| a.path.cmp(&b.path));
    Ok(out)
}

/// A card opened for exclusive raw access: what the card writer writes
/// through. Offsets and lengths of writes and reads are multiples of the
/// sector size; reads bypass the host's cache.
pub trait Target {
    fn size(&self) -> u64;
    fn sector_bytes(&self) -> u64;
    /// What the open handle says now (the card's lock switch, a read-only
    /// medium), not what the listing said.
    fn read_only(&self) -> bool;
    fn write_at(&mut self, offset: u64, data: &[u8]) -> Result<()>;
    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> Result<()>;
    fn flush(&mut self) -> Result<()>;
    /// Ejects the card before the handle is released, where the host can.
    fn eject(&mut self) -> Result<()>;
}

/// A regular file as a card: tests, fake drives, and `card-assemble`.
pub struct FileTarget {
    file: File,
    size: u64,
    sector: u64,
    read_only: bool,
}

impl FileTarget {
    /// An existing file of `size` bytes (at least), opened to read and write.
    pub fn open(path: &Path, size: u64, sector: u64) -> Result<FileTarget> {
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .open(path)
            .with_context(|| format!("opening {}", path.display()))?;
        let meta = file.metadata()?;
        let have = meta.len();
        if have < size {
            anyhow::bail!("{} is {have} bytes, not {size}", path.display());
        }
        Ok(FileTarget {
            file,
            size,
            sector,
            read_only: meta.permissions().readonly(),
        })
    }

    /// An existing file of `size` bytes (at least), opened only to read:
    /// its writes fail.
    pub fn open_read(path: &Path, size: u64, sector: u64) -> Result<FileTarget> {
        let file = File::open(path).with_context(|| format!("opening {}", path.display()))?;
        let have = file.metadata()?.len();
        if have < size {
            anyhow::bail!("{} is {have} bytes, not {size}", path.display());
        }
        Ok(FileTarget {
            file,
            size,
            sector,
            read_only: true,
        })
    }

    /// A new file of `size` bytes, all zero.
    pub fn create(path: &Path, size: u64) -> Result<FileTarget> {
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(true)
            .open(path)
            .with_context(|| format!("creating {}", path.display()))?;
        file.set_len(size)?;
        Ok(FileTarget {
            file,
            size,
            sector: 512,
            read_only: false,
        })
    }
}

impl Target for FileTarget {
    fn size(&self) -> u64 {
        self.size
    }
    fn sector_bytes(&self) -> u64 {
        self.sector
    }
    fn read_only(&self) -> bool {
        self.read_only
    }
    fn write_at(&mut self, offset: u64, data: &[u8]) -> Result<()> {
        if crate::util::add(offset, data.len() as u64)? > self.size {
            anyhow::bail!("a write at {offset} runs past the end of the drive");
        }
        self.file.seek(SeekFrom::Start(offset))?;
        self.file.write_all(data)?;
        Ok(())
    }
    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> Result<()> {
        if crate::util::add(offset, buf.len() as u64)? > self.size {
            anyhow::bail!("a read at {offset} runs past the end of the drive");
        }
        self.file.seek(SeekFrom::Start(offset))?;
        self.file.read_exact(buf)?;
        Ok(())
    }
    fn flush(&mut self) -> Result<()> {
        self.file.sync_all()?;
        Ok(())
    }
    fn eject(&mut self) -> Result<()> {
        Ok(())
    }
}

/// Where disks come from and how one is opened: the host's drive layer, or
/// fakes in tests.
pub trait DriveHost {
    /// Every whole disk the host reports.
    fn disks(&self) -> Result<Vec<RawDisk>>;
    /// Unmounts every volume of `raw`, asks for permission (the
    /// `allow_disk_access` prompt) and opens it for exclusive raw access.
    ///
    /// The process that holds the handle applies the rules again from what
    /// the handle reports (linux-cfw-flow 5.4 step 3, 5.6): it refuses a
    /// system, virtual or internal disk (`drive_changed`) before it returns
    /// the target. The card writer then checks [`Target::read_only`] and
    /// computes the fingerprint (which covers the size and the partition
    /// table) from the handle.
    fn open(&self, raw: &RawDisk, rep: &Reporter) -> Result<Box<dyn Target>>;
    /// The games drive at `games_start` of `raw`, a disk it reports with no
    /// partition table ([`library_in`] over a raw read), without asking for
    /// permission: the drive layer reads the disk's first sectors this way
    /// for its table already. None when there is none, or the disk can't be
    /// read so.
    fn library_without_table(&self, raw: &RawDisk, games_start: u64) -> Option<Library>;
}

/// This computer's drives.
pub struct System;

fn no_drive_layer() -> anyhow::Error {
    EngineError::new(
        Code::UnsupportedHost,
        "this version of Thimsy Installer can't list or write cards on this computer yet",
    )
    .hint("Writing cards from this computer isn't ready yet in this version of Thimsy Installer.")
    .into()
}

impl DriveHost for System {
    fn disks(&self) -> Result<Vec<RawDisk>> {
        if let Some(fake) = test_disks() {
            return fake;
        }
        Err(no_drive_layer())
    }

    fn open(&self, raw: &RawDisk, rep: &Reporter) -> Result<Box<dyn Target>> {
        let Some(file) = raw.file.as_ref().filter(|_| test_disks().is_some()) else {
            return Err(no_drive_layer());
        };
        ask_permission(rep);
        if test_elevation_declined() {
            return Err(EngineError::new(
                Code::ElevationDeclined,
                "permission to write the card was declined",
            )
            .hint("Try again, and allow Thimsy Installer to write the card when asked.")
            .into());
        }
        let t = FileTarget::open(file, raw.bytes, raw.sector_bytes as u64)?;
        Ok(Box::new(t))
    }

    fn library_without_table(&self, raw: &RawDisk, games_start: u64) -> Option<Library> {
        let file = raw.file.as_ref().filter(|_| test_disks().is_some())?;
        let mut t = FileTarget::open_read(file, raw.bytes, raw.sector_bytes as u64).ok()?;
        library_in(&mut t, games_start)
    }
}

/// The `allow_disk_access` prompt, worded for this computer.
pub fn ask_permission(rep: &Reporter) {
    match crate::host::Host::current() {
        crate::host::Host::Windows => rep.prompt(
            "allow_disk_access",
            "Allow Thimsy Installer to write the card",
            "Windows will ask whether Thimsy Installer may make changes. Choose Yes.",
            None,
        ),
        crate::host::Host::Macos => rep.prompt(
            "allow_disk_access",
            "Allow Thimsy Installer to write the card",
            "Enter your Mac's password to let Thimsy Installer write the card.",
            None,
        ),
        _ => rep.prompt(
            "allow_disk_access",
            "Allow Thimsy Installer to write the card",
            "Enter your password to let Thimsy Installer write the card.",
            None,
        ),
    }
}

/// Fake drives backed by files: their partition table and offsets read from
/// the file, so a fingerprint after a write matches the file's contents.
pub fn fake_disks(list: Vec<RawDisk>) -> Result<Vec<RawDisk>> {
    let mut out = Vec::new();
    for mut r in list {
        if let Some(path) = r.file.clone() {
            let mut t = FileTarget::open(&path, r.bytes, r.sector_bytes as u64)?;
            let ss = r.sector_bytes as u64;
            let summary = crate::gpt::summary(&mut |o, b| t.read_at(o, b), ss, r.bytes)?;
            let old = std::mem::take(&mut r.partitions);
            let reported = |o: u64| RawPartition {
                offset: o,
                bytes: 0,
                filesystem: None,
                label: None,
            };
            r.partitions = summary
                .offsets
                .iter()
                .map(|&o| {
                    let found = old.iter().find(|p| p.offset == o).cloned();
                    found.unwrap_or_else(|| reported(o))
                })
                .collect();
            r.table_id = summary.id;
        }
        out.push(r);
    }
    Ok(out)
}

#[cfg(not(test))]
fn test_disks() -> Option<Result<Vec<RawDisk>>> {
    #[cfg(feature = "test-hooks")]
    if let Ok(path) = std::env::var("THIMSY_TEST_DRIVES") {
        let read = || -> Result<Vec<RawDisk>> {
            let text =
                std::fs::read_to_string(&path).with_context(|| format!("reading {path}"))?;
            let list: Vec<RawDisk> = serde_json::from_str(&text).context("THIMSY_TEST_DRIVES")?;
            fake_disks(list)
        };
        return Some(read());
    }
    None
}

#[cfg(not(test))]
fn test_elevation_declined() -> bool {
    #[cfg(feature = "test-hooks")]
    if std::env::var("THIMSY_TEST_ELEVATION").is_ok_and(|v| v == "decline") {
        return true;
    }
    false
}

// Kept last: `dev i18n-strings` stops reading a file at its first test-only
// item.

#[cfg(test)]
fn test_disks() -> Option<Result<Vec<RawDisk>>> {
    test::DISKS.with(|d| d.borrow().clone()).map(fake_disks)
}

#[cfg(test)]
fn test_elevation_declined() -> bool {
    test::DECLINE.with(|d| d.get())
}

/// Test hooks, per thread: the disks [`System`] reports, and whether the
/// permission prompt is declined.
#[cfg(test)]
pub(crate) mod test {
    use std::cell::{Cell, RefCell};
    thread_local! {
        pub static DISKS: RefCell<Option<Vec<super::RawDisk>>> = const { RefCell::new(None) };
        pub static DECLINE: Cell<bool> = const { Cell::new(false) };
    }
}
