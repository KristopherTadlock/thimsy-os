//! The drives a Thimsy Linux card can be written to: which ones are offered,
//! how each is described, the fingerprint the user's confirmation is bound
//! to, and the handle the card writer writes through (plan 8.5,
//! linux-cfw-flow 5.2, docs/sd-card-detection.md).
//!
//! Only SD cards are targets (OA-61): a card in a built-in SD slot or in a
//! USB card reader. The drive layers report evidence ([`RawDisk`]); the
//! rules that decide are here, never in the app or a drive layer:
//!
//! - `sd`: the host says the SD protocol, the disk is in an SD slot, behind
//!   a PCI card reader or a reader driver, or it is a USB reader known by
//!   its id, by a second slot, by an empty slot or by its name. Offered.
//! - `maybe`: a USB device that can't be told apart either way (many
//!   readers name themselves "Mass Storage Device" or even "USB Flash
//!   Disk", and some report their card as a fixed disk), one with signs
//!   of both a reader and a disk or flash drive, and a disk on another bus
//!   that names itself a card reader. Listed with a note; its Write needs
//!   the card's size typed. Never hidden: a possible card is always listed.
//! - Never listed: virtual disks, eMMC, every other disk on
//!   SATA, ATA, NVMe, SAS, SCSI, RAID, PCIe, Thunderbolt, FireWire or
//!   another bus without SD evidence, USB disks (a SATA or NVMe bridge, a
//!   medium the device itself says spins, or "SSD" or "HDD" in the name
//!   with no reader's name), and USB flash drives (by id, udisks' thumb
//!   flag or brand name) with no sign of a reader.
//!
//! A slot with no card is listed (`no_card`), so the user sees the reader
//! was found; a device that didn't answer is listed with the reason
//! (`not_responding`), never dropped. Both are refused, as read-only and
//! too-small cards are. A card that holds the computer's running system (a
//! computer started from its SD card) is listed too, refused as `system`,
//! never hidden (OA-65 item 2): the rules above decide whether it is a
//! card, and the system flag only refuses it. Cards over 512 GB and cards
//! with NTFS, APFS, HFS+, ext4 or BitLocker volumes need the typed
//! confirmation too.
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
//! per-thread hooks in unit tests). [`Prober`] is what every drive layer
//! probes its devices with, so one hung device never holds up the others.

use crate::error::{Code, EngineError};
use crate::events::Reporter;
use anyhow::{Context, Result};
use serde::{Deserialize, Serialize};
use std::collections::HashSet;
use std::fs::{File, OpenOptions};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::{mpsc, Arc, Mutex};
use std::time::{Duration, Instant};

/// Drives above this need the typed confirmation (plan 8.5's guess).
pub const LARGE_BYTES: u64 = 512_000_000_000;
/// Filesystems whose presence needs the typed confirmation.
pub const FOREIGN_FILESYSTEMS: &[&str] = &["ntfs", "apfs", "hfs+", "hfsplus", "ext4", "bitlocker"];

/// How long one device may take to answer before it is listed as not
/// responding.
pub const PROBE_TIMEOUT: Duration = Duration::from_secs(3);
/// `drives --watch` lists again at least this often: the fallback for a
/// change the host's events miss (a card put into a reader that was already
/// plugged in raises no device event on Windows).
pub const POLL: Duration = Duration::from_secs(2);
/// After a change event, the watch waits until the host has been quiet
/// this long (one plug-in brings the device, each slot, then its volumes).
pub const SETTLE: Duration = Duration::from_millis(400);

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

/// Whether the host got an answer from the device.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Probe {
    #[default]
    Ok,
    /// It didn't answer within [`PROBE_TIMEOUT`].
    Timeout,
    /// It answered with an error.
    Error,
}

impl Probe {
    pub fn as_str(self) -> &'static str {
        match self {
            Probe::Ok => "ok",
            Probe::Timeout => "timeout",
            Probe::Error => "error",
        }
    }
}

/// The USB device a disk sits behind, from the disk's ancestors.
#[derive(Debug, Clone, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct UsbId {
    /// Four hex digits each ("0bda", "0158"), either case.
    pub vid: String,
    pub pid: String,
    /// The USB mass storage interface: every slot (LUN) of one reader has
    /// the same one, and no other device has it.
    #[serde(default)]
    pub interface: String,
    #[serde(default)]
    pub serial: String,
}

impl UsbId {
    /// `vid:pid` in lower case ("0bda:0158").
    pub fn id(&self) -> String {
        format!("{}:{}", self.vid, self.pid).to_ascii_lowercase()
    }
}

/// The PCI device a disk sits behind: the controller nearest the disk, not
/// a bridge or root port above it.
#[derive(Debug, Clone, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct PciId {
    /// Four hex digits each ("10ec", "525a"), either case.
    pub vendor: String,
    pub device: String,
    /// Class and subclass, at least four hex digits ("0805" is an SD host
    /// controller, "ff00" Realtek's own readers), or empty.
    #[serde(default)]
    pub class: String,
}

/// Realtek's PCIe card readers (Linux `rtsx_pcr.c`): class ff00, so the SD
/// host class doesn't find them.
#[rustfmt::skip]
const REALTEK_PCI_READERS: &[&str] = &[
    "5209", "5227", "5228", "5229", "522a", "5249", "524a", "525a", "5260", "5261", "5264",
    "5286", "5287", "5289",
];

/// Other PCI card readers by vendor:device: Genesys GL9750/GL9755, JMicron
/// JMB38x/JMB39x card functions, O2Micro/BayHub and Ricoh SD hosts, Alcor
/// AU6601/AU6621/AU6625. Most of them also say class 0805; the list is for
/// those whose driver reports another class. Only card functions: the same
/// vendors make SATA (JMicron 197b:236x) and FireWire (Ricoh 1180:e832,
/// O2Micro 1217:00f7) controllers, which must never count.
#[rustfmt::skip]
const OTHER_PCI_READERS: &[&str] = &[
    "17a0:9750", "17a0:9755", "197b:2381", "197b:2382", "197b:2383", "197b:2384", "197b:2391",
    "197b:2392", "1217:8520", "1217:8620", "1217:8621", "1180:e822", "1180:e823", "1aea:6601",
    "1aea:6621", "1aea:6625",
];

impl PciId {
    /// An SD host controller (class 0805) or a known card reader.
    pub fn is_reader(&self) -> bool {
        let class = self.class.to_ascii_lowercase();
        let vendor = self.vendor.to_ascii_lowercase();
        let device = self.device.to_ascii_lowercase();
        class.starts_with("0805")
            || (vendor == "10ec" && REALTEK_PCI_READERS.contains(&device.as_str()))
            || OTHER_PCI_READERS.contains(&format!("{vendor}:{device}").as_str())
    }
}

/// Windows enumerators of card readers' own drivers (Rufus `GetDevices`,
/// Raspberry Pi Imager's `drivelist_windows.cpp`): the first part of the
/// device instance ID of the disk or of an ancestor below its USB or PCI
/// device. Both spellings of Realtek's USB one are in use.
#[rustfmt::skip]
const READER_ENUMERATORS: &[&str] = &[
    "SD", "PCISTOR", "RTSOR", "RTSPER", "RTSUER", "RTUSER", "CMIUCR", "EUCR", "JMCR", "JMCF",
    "RIMMPTSK", "RIMSPTSK", "RISD", "RIXDPTSK", "TI21SONY", "ESD7SK", "ESM7SK", "O2MD", "O2SD",
    "VIACR", "GLREADER", "BHT",
];

/// Linux and macOS drivers that only ever drive card readers: the USB
/// storage sub-drivers for readers (`drivers/usb/storage/Makefile`; not
/// `ums-cypress`, `ums-isd200` or `ums-onetouch`, which are ATA bridges and
/// disks), Realtek's reader drivers, the SD host drivers, and macOS's
/// built-in SDXC slot.
#[rustfmt::skip]
const READER_DRIVERS: &[&str] = &[
    "ums-realtek", "ums-eneub6250", "ums-alauda", "ums-datafab", "ums-jumpshot", "ums-sddr09",
    "ums-sddr55", "ums-usbat", "rtsx_usb", "rtsx_usb_sdmmc", "rtsx_pci", "rtsx_pci_sdmmc",
    "rts5208", "sdhci", "sdhci-pci", "sdhci-acpi", "applesdxc",
];

/// USB card readers by vendor:product (usb.ids, udisks' 80-udisks2.rules):
/// Realtek, Genesys, Alcor, Transcend, Apple's built-in readers, Kingston,
/// SanDisk ImageMate and MobileMate, Lexar, Super Top, Gembird, SMSC, ITE,
/// Silicon Motion and Belkin. Not every id of these vendors: the same
/// vendors make flash drives and disk bridges (Genesys 05e3:070a and
/// 05e3:070f are flash drives, 05e3:0718 a SATA bridge).
#[rustfmt::skip]
const READER_USB_IDS: &[&str] = &[
    "0bda:0103", "0bda:0109", "0bda:0111", "0bda:0115", "0bda:0116", "0bda:0119", "0bda:0129",
    "0bda:0138", "0bda:0139", "0bda:0140", "0bda:0151", "0bda:0153", "0bda:0158", "0bda:0159",
    "0bda:0184", "0bda:0186", "0bda:0301", "0bda:0307", "0bda:0316", "0bda:0326",
    "05e3:0703", "05e3:0704", "05e3:0705", "05e3:0706", "05e3:0707", "05e3:0708", "05e3:0709",
    "05e3:070e", "05e3:0710", "05e3:0711", "05e3:0715", "05e3:0716", "05e3:0717", "05e3:0722",
    "05e3:0723", "05e3:0726", "05e3:0727", "05e3:0732", "05e3:0736", "05e3:0738", "05e3:0741",
    "05e3:0743", "05e3:0748", "05e3:0749", "05e3:0751", "05e3:0752", "05e3:0760", "05e3:0927",
    "058f:6232", "058f:6331", "058f:6332", "058f:6335", "058f:6360", "058f:6361", "058f:6362",
    "058f:6364", "058f:6366", "058f:6377", "058f:9330", "058f:9360", "058f:9361", "058f:9368",
    "8564:4000", "05ac:8403", "05ac:8404", "05ac:8406", "0951:1606",
    "0781:a7c1", "0781:a7e8", "0781:b2b3", "0781:b2b5", "0781:b4b5", "0781:b6b7", "0781:cfc9",
    "0781:8888", "0781:8889", "0781:8919", "0781:8989", "0781:9219", "0781:9393", "0781:9919",
    "0781:9999",
    "05dc:b018", "05dc:b047", "05dc:b049", "05dc:b051", "05dc:b054",
    "14cd:1212", "14cd:121c", "14cd:121f", "14cd:123a", "14cd:125c", "14cd:127b", "14cd:168a",
    "14cd:6700", "14cd:6900", "14cd:8123", "14cd:8125",
    "1908:0226", "0424:20fc", "0424:2228", "0424:223a", "0424:4060", "0424:4063", "0424:4064",
    "048d:1336", "048d:1345", "090c:1132", "090c:6000", "090c:6200", "050d:0248",
    "0bda:0177",
];

/// USB SATA and NVMe bridges (disks, never cards): JMicron, ASMedia,
/// Realtek's RTL9210, Genesys, Super Top and others.
#[rustfmt::skip]
const BRIDGE_USB_IDS: &[&str] = &[
    "152d:0539", "152d:0562", "152d:0567", "152d:0578", "152d:0583", "152d:2338", "174c:1153",
    "174c:5106", "174c:5136", "174c:55aa", "0bda:9210", "2537:1068", "05e3:0718", "05e3:0719",
    "05e3:0731",
];

/// USB flash drives by vendor:product: SanDisk Cruzer Blade, Cruzer Fit,
/// Cruzer Glide, Ultra, Ultra Fit and Extreme, Alcor's flash drives and
/// Kingston DataTravelers.
#[rustfmt::skip]
const FLASH_USB_IDS: &[&str] = &[
    "0781:5567", "0781:5571", "0781:5575", "0781:5580", "0781:5581", "0781:5583", "058f:6387",
    "058f:9380", "058f:9381", "0951:1642", "0951:1643", "0951:1665", "0951:1666",
];

/// Words in a USB device's vendor and model that only card readers use
/// (Rufus `str_adjust`, udisks' `*Reader*SD*`).
#[rustfmt::skip]
const READER_NAMES: &[&str] = &[
    "card reader", "cardreader", "card-reader", "card_reader", "multi-card", "multicard",
    "multiple card", "sd/mmc", "sd card", "sd-card", "sdcard", "microsd", "micro sd", "sdxc",
    "sdhc", "usd card", "compact flash", "xd-picture", "sm/xd", "ms/ms-pro", "memory stick",
    "o2micro", "bayhub", "imagemate", "mobilemate",
];

/// Words that only disks use.
const DISK_NAMES: &[&str] = &["ssd", "hdd", "sata", "nvme", "hard disk", "hard drive"];

/// Brand names that only flash drives use. Not "Flash Disk" or "USB Disk":
/// nameless readers call themselves that too.
#[rustfmt::skip]
const FLASH_NAMES: &[&str] = &[
    "cruzer", "datatraveler", "jetflash", "pen drive", "pendrive", "thumb drive",
];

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

/// What a host reports about one whole disk: what it is, and the evidence
/// [`classify`] decides by. Where each field comes from on each host is in
/// docs/sd-card-detection.md.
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
    /// 0 when there is no card in the slot.
    pub bytes: u64,
    #[serde(default = "default_sector")]
    pub sector_bytes: u32,
    #[serde(default)]
    pub read_only: bool,
    /// The medium can be taken out (the SCSI removable bit); meaningless
    /// when there is no medium. Not proof either way on USB: some readers
    /// report their card as a fixed disk, so on USB the rules never use it.
    #[serde(default)]
    pub removable_media: bool,
    /// A medium is in: false for a reader's empty slot (then `bytes` is 0
    /// and there are no partitions).
    #[serde(default = "yes")]
    pub media: bool,
    /// Whether the device answered; when it didn't, the fields it would
    /// have given are left at their defaults.
    #[serde(default)]
    pub probe: Probe,
    /// Why it didn't answer, in a few words.
    #[serde(default)]
    pub problem: String,
    /// The host says the SD protocol (Windows `BusTypeSd`, macOS "Secure
    /// Digital").
    #[serde(default)]
    pub sd_proto: bool,
    /// A Linux mmcblk device's card type: `SD`, `SDcombo`, `MMC`, `SDIO`,
    /// or empty.
    #[serde(default)]
    pub mmc_type: String,
    /// Soldered-on eMMC (Linux type `MMC`, its boot and RPMB areas, Windows
    /// `BusTypeMmc`): the computer's own storage.
    #[serde(default)]
    pub emmc: bool,
    /// The USB device the disk sits behind.
    #[serde(default)]
    pub usb: Option<UsbId>,
    /// Run by USB Attached SCSI.
    #[serde(default)]
    pub uas: bool,
    /// The PCI controller the disk sits behind.
    #[serde(default)]
    pub pci: Option<PciId>,
    /// Windows: the enumerator of the disk's own device or of the reader's
    /// device below its USB or PCI device (`RTSPER`, `SD`, `USBSTOR`).
    #[serde(default)]
    pub enumerator: String,
    /// Linux and macOS: the driver of the reader's USB interface or PCI
    /// device (`usb-storage`, `uas`, `ums-realtek`, `rtsx_pci`).
    #[serde(default)]
    pub driver: String,
    /// udisks says a thumb drive (`ID_DRIVE_THUMB`).
    #[serde(default)]
    pub thumb: bool,
    /// What the device itself reports of its medium's rotation: true for a
    /// rotation rate above 1 rpm (ATA IDENTIFY word 217, SCSI VPD page B1,
    /// udisks `RotationRate` above 0, Windows'
    /// `StorageDeviceSeekPenaltyProperty` when it answers, macOS "Medium
    /// Type" "Rotational"), false for a non-rotating one, None when it
    /// doesn't say. Never Linux's sysfs `queue/rotational`: it stays 1 on
    /// USB storage, readers and flash drives too, since the kernel doesn't
    /// ask usb-storage devices for page B1.
    #[serde(default)]
    pub spinning: Option<bool>,
    /// The slot's key, the same whatever card is in it: Windows the disk's
    /// device instance ID, Linux its sysfs device path, macOS its IOService
    /// path.
    #[serde(default)]
    pub slot: String,
    /// Which slot of its reader (the SCSI LUN), when it has several.
    #[serde(default)]
    pub lun: Option<u32>,
    /// Holds the running system, its boot files, swap or a page file. Such a
    /// card is listed and refused (`system`), never written.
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

fn yes() -> bool {
    true
}

impl RawDisk {
    /// A disk with a medium in it that answered, on `bus`, and nothing else
    /// known: what drive layers and tests fill in from.
    pub fn new(path: impl Into<String>, bus: Bus, bytes: u64) -> RawDisk {
        RawDisk {
            path: path.into(),
            bus,
            vendor: String::new(),
            model: String::new(),
            serial: String::new(),
            bytes,
            sector_bytes: 512,
            read_only: false,
            removable_media: false,
            media: true,
            probe: Probe::Ok,
            problem: String::new(),
            sd_proto: false,
            mmc_type: String::new(),
            emmc: false,
            usb: None,
            uas: false,
            pci: None,
            enumerator: String::new(),
            driver: String::new(),
            thumb: false,
            spinning: None,
            slot: String::new(),
            lun: None,
            system: false,
            virtual_disk: false,
            table_id: String::new(),
            partitions: Vec::new(),
            mounted: Vec::new(),
            file: None,
        }
    }

    /// The device answered, so its fields mean what they say.
    pub fn answered(&self) -> bool {
        self.probe == Probe::Ok
    }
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
    /// `sd` or `maybe`.
    pub kind: &'static str,
    /// What showed an `sd` drive is a card: `sd_protocol`, `sd_slot`,
    /// `pci_reader`, `reader_driver`, `usb_id`, `multi_slot`, `empty_slot`
    /// or `name`. Null for `maybe`.
    pub reader: Option<&'static str>,
    pub bus: &'static str,
    pub vendor: String,
    pub model: String,
    pub serial: String,
    /// `vid:pid` of the USB device it sits behind.
    pub usb_id: Option<String>,
    pub slot: String,
    pub lun: Option<u32>,
    /// A card is in it.
    pub media: bool,
    /// `ok`, `timeout` or `error`.
    pub probe: &'static str,
    /// Why it didn't answer, in the host's own words, when it gave any
    /// (Windows' system message, in the system's language). The app shows
    /// its own text from `probe`.
    pub problem: Option<String>,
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
    /// `unsure`, `large` or `filesystems`, when typed.
    pub confirm_reason: Option<&'static str>,
    /// `system`, `not_responding`, `no_card`, `read_only` or `too_small`.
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

/// What [`identify`] decided about a disk.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Verdict {
    /// An SD card's slot, and what showed it.
    Sd(&'static str),
    /// A USB device that may hold a card: listed, with the typed
    /// confirmation.
    Maybe,
    /// Not a card: never listed.
    Never,
}

/// Whether `raw` is an SD card's slot, by the rules of the module's docs.
/// `listing` is every disk of the same listing (`raw` may be among them):
/// a second disk under the same USB interface is a second slot of one
/// reader. Nothing here depends on earlier listings, so the fresh listing
/// `card-write` checks against decides the same. Whether the disk holds the
/// running system doesn't count here: a card that does is still a card,
/// which [`classify`] lists and refuses.
pub fn identify(raw: &RawDisk, listing: &[RawDisk]) -> Verdict {
    if raw.virtual_disk || raw.bus == Bus::Virtual {
        return Verdict::Never;
    }
    // eMMC is soldered on: the computer's own storage, on SD hosts too.
    let mmc = raw.mmc_type.to_ascii_lowercase();
    if raw.emmc || mmc == "mmc" || mmc == "sdio" {
        return Verdict::Never;
    }
    // Firm: the host says SD, or the disk sits behind a reader.
    if raw.sd_proto || mmc == "sd" || mmc == "sdcombo" {
        return Verdict::Sd("sd_protocol");
    }
    if matches!(raw.bus, Bus::Sd | Bus::Mmc) {
        return Verdict::Sd("sd_slot");
    }
    if raw.pci.as_ref().is_some_and(PciId::is_reader) {
        return Verdict::Sd("pci_reader");
    }
    let enumerator = raw.enumerator.to_ascii_uppercase();
    let driver = raw.driver.to_ascii_lowercase();
    if READER_ENUMERATORS.contains(&enumerator.as_str())
        || READER_DRIVERS.contains(&driver.as_str())
    {
        return Verdict::Sd("reader_driver");
    }
    let name = format!("{} {}", raw.vendor, raw.model).to_ascii_lowercase();
    let reader_name = READER_NAMES.iter().any(|n| name.contains(n))
        || (name.contains("reader") && name.contains("sd"));
    let disk_name = DISK_NAMES.iter().any(|n| name.contains(n));
    // Every other bus: internal disks, eSATA, Thunderbolt and FireWire. A
    // built-in reader on a driver no table knows still names itself, and
    // its card can be taken out.
    if raw.bus != Bus::Usb && raw.usb.is_none() {
        let takes_cards = raw.removable_media || !raw.media || !raw.answered();
        if reader_name && !disk_name && takes_cards {
            return Verdict::Maybe;
        }
        return Verdict::Never;
    }
    // USB. A disk's own hardware first: no card reader has a SATA or NVMe
    // bridge, and none spins. Multi-bay docks have a slot per bay.
    let id = raw.usb.as_ref().map(UsbId::id);
    let id = id.as_deref();
    if id.is_some_and(|i| BRIDGE_USB_IDS.contains(&i)) || raw.spinning == Some(true) {
        return Verdict::Never;
    }
    if id.is_some_and(|i| READER_USB_IDS.contains(&i)) {
        return Verdict::Sd("usb_id");
    }
    // A disk's name, unless it names a reader too.
    if disk_name && !reader_name {
        return Verdict::Never;
    }
    let flash = id.is_some_and(|i| FLASH_USB_IDS.contains(&i))
        || raw.thumb
        || FLASH_NAMES.iter().any(|n| name.contains(n));
    let interface = raw
        .usb
        .as_ref()
        .map(|u| u.interface.as_str())
        .filter(|i| !i.is_empty());
    let sibling = interface.is_some_and(|mine| {
        listing.iter().any(|d| {
            d.path != raw.path && d.usb.as_ref().is_some_and(|u| u.interface == mine)
        })
    });
    // A flash drive always has its medium.
    let empty = raw.answered() && !raw.media;
    let signs = [
        (sibling, "multi_slot"),
        (empty, "empty_slot"),
        (reader_name, "name"),
    ];
    let sign = signs.into_iter().find_map(|(seen, how)| seen.then_some(how));
    match sign {
        // A reader's sign, and a disk's or flash drive's too.
        Some(_) if disk_name || flash => Verdict::Maybe,
        Some(how) => Verdict::Sd(how),
        None if flash => Verdict::Never,
        // Nothing either way, a fixed medium included: some readers report
        // their card so.
        None => Verdict::Maybe,
    }
}

/// The drive as listed, or None when it is never listed ([`identify`]).
pub fn classify(raw: &RawDisk, listing: &[RawDisk], needs: Option<Needs>) -> Option<Drive> {
    let (kind, reader) = match identify(raw, listing) {
        Verdict::Sd(how) => ("sd", Some(how)),
        Verdict::Maybe => ("maybe", None),
        Verdict::Never => return None,
    };
    // A card that answered: only then are its size and volumes known.
    let card = raw.answered() && raw.media;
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
    let confirm_reason = if kind == "maybe" {
        Some("unsure")
    } else if card && raw.bytes > LARGE_BYTES {
        Some("large")
    } else if card
        && filesystems
            .iter()
            .any(|f| FOREIGN_FILESYSTEMS.contains(&f.as_str()))
    {
        Some("filesystems")
    } else {
        None
    };
    let refused = if raw.system {
        Some("system")
    } else if !raw.answered() {
        Some("not_responding")
    } else if !raw.media {
        Some("no_card")
    } else if raw.read_only {
        Some("read_only")
    } else if needs.is_some_and(|n| raw.bytes < n.min_bytes) {
        Some("too_small")
    } else {
        None
    };
    // The host's own words, when it gave any; the app says the rest in the
    // user's language, from `probe`.
    let problem = (!raw.answered() && !raw.problem.is_empty()).then(|| raw.problem.clone());
    let library = needs.filter(|_| card).and_then(|n| {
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
        reader,
        bus: raw.bus.as_str(),
        vendor: raw.vendor.clone(),
        model: raw.model.clone(),
        serial: raw.serial.clone(),
        usb_id: raw.usb.as_ref().map(UsbId::id),
        slot: raw.slot.clone(),
        lun: raw.lun,
        media: raw.media,
        probe: raw.probe.as_str(),
        problem,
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

/// [`classify`], and for a card with no partition table (with `needs`) the
/// games drive the host finds at the games start
/// ([`DriveHost::library_without_table`]).
pub fn describe(
    host: &dyn DriveHost,
    raw: &RawDisk,
    listing: &[RawDisk],
    needs: Option<Needs>,
) -> Option<Drive> {
    let mut d = classify(raw, listing, needs)?;
    if let Some(n) = needs {
        let card = raw.answered() && raw.media;
        if card && d.library.is_none() && raw.table_id.is_empty() {
            d.library = host.library_without_table(raw, n.games_start);
        }
    }
    Some(d)
}

/// The drives to offer, sorted by path.
pub fn list(host: &dyn DriveHost, needs: Option<Needs>) -> Result<Vec<Drive>> {
    let disks = host.disks()?;
    let mut out: Vec<Drive> = disks
        .iter()
        .filter_map(|r| describe(host, r, &disks, needs))
        .collect();
    out.sort_by(|a, b| a.path.cmp(&b.path));
    Ok(out)
}

/// `drives --watch`: a listing now, then again after every change the host
/// reports (once it has settled) and at least every [`POLL`]; each is given
/// to `out` only when it differs from the last. Ends when `out` returns
/// false, or with the error when a listing fails (the host can't list its
/// drives at all: one device that fails is a row of its own).
pub fn watch(
    host: &dyn DriveHost,
    needs: Option<Needs>,
    out: &mut dyn FnMut(&[Drive]) -> bool,
) -> Result<()> {
    let mut last: Option<Vec<Drive>> = None;
    loop {
        let seen = list(host, needs)?;
        if last.as_ref() != Some(&seen) {
            if !out(seen.as_slice()) {
                return Ok(());
            }
            last = Some(seen);
        }
        if host.wait_for_change(POLL) {
            // A few more events may follow; a host that never goes quiet
            // still gets listed.
            for _ in 0..10 {
                if !host.wait_for_change(SETTLE) {
                    break;
                }
            }
        }
    }
}

/// The set of slots whose probe still runs, shared with the probe threads.
type Busy = Arc<Mutex<HashSet<String>>>;

/// Takes a slot out of [`Busy`] when its probe thread ends, also when the
/// probe panics.
struct Release(Busy, String);

impl Drop for Release {
    fn drop(&mut self) {
        self.0
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .remove(&self.1);
    }
}

/// How every drive layer asks its devices for their details: each device in
/// its own thread, all at once, so one hung device (a sick card, a reader
/// that never answers) never hides the others or holds up the listing.
/// Kept for the life of the drive layer: a probe that is still running
/// isn't started again.
#[derive(Default)]
pub struct Prober {
    busy: Busy,
}

impl Prober {
    pub fn new() -> Prober {
        Prober::default()
    }

    /// `probe` for each of `slots` (each with its slot key), waiting at
    /// most `limit` (counted from the start, as they all run together). A
    /// slot whose probe hasn't ended gives `late` (a [`RawDisk`] with
    /// [`Probe::Timeout`], from what the host knew without asking the
    /// device) and is left running; while it runs, the slot gives `late`
    /// at once. In the order of `slots`.
    pub fn run<S, F, L>(
        &self,
        slots: Vec<(String, S)>,
        limit: Duration,
        probe: F,
        late: L,
    ) -> Vec<RawDisk>
    where
        S: Clone + Send + 'static,
        F: Fn(S) -> RawDisk + Send + Sync + 'static,
        L: Fn(&S) -> RawDisk,
    {
        let start = Instant::now();
        let probe = Arc::new(probe);
        let (tx, rx) = mpsc::channel::<(usize, RawDisk)>();
        let mut done: Vec<Option<RawDisk>> = vec![None; slots.len()];
        let mut waiting = 0;
        for (i, (key, slot)) in slots.iter().enumerate() {
            let fresh = self
                .busy
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .insert(key.clone());
            if !fresh {
                done[i] = Some(late(slot));
                continue;
            }
            let release = Release(Arc::clone(&self.busy), key.clone());
            let (tx, probe, slot) = (tx.clone(), Arc::clone(&probe), slot.clone());
            waiting += 1;
            std::thread::spawn(move || {
                let raw = (*probe)(slot);
                // Free first: the next run may start as soon as this is in.
                drop(release);
                let _ = tx.send((i, raw));
            });
        }
        drop(tx);
        while waiting > 0 {
            let left = limit.saturating_sub(start.elapsed());
            match rx.recv_timeout(left) {
                Ok((i, raw)) => {
                    done[i] = Some(raw);
                    waiting -= 1;
                }
                Err(_) => break,
            }
        }
        done.into_iter()
            .zip(&slots)
            .map(|(raw, (_, slot))| raw.unwrap_or_else(|| late(slot)))
            .collect()
    }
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
    /// disk that [`identify`] says is no card, an empty slot and a system
    /// or virtual disk (`drive_changed`) before it returns the target. The
    /// card writer then checks [`Target::read_only`] and
    /// computes the fingerprint (which covers the size and the partition
    /// table) from the handle.
    fn open(&self, raw: &RawDisk, rep: &Reporter) -> Result<Box<dyn Target>>;
    /// The games drive at `games_start` of `raw`, a disk it reports with no
    /// partition table ([`library_in`] over a raw read), without asking for
    /// permission: the drive layer reads the disk's first sectors this way
    /// for its table already. None when there is none, or the disk can't be
    /// read so.
    fn library_without_table(&self, raw: &RawDisk, games_start: u64) -> Option<Library>;
    /// Waits until the host reports that a disk came, went or changed (a
    /// card put in or taken out), or `timeout` passes; true for a change.
    /// Drive layers wait on their host's events (Windows
    /// `CM_Register_Notification`, macOS DiskArbitration, Linux UDisks2
    /// signals); without events it just waits, and the watch's poll finds
    /// the change.
    fn wait_for_change(&self, timeout: Duration) -> bool {
        std::thread::sleep(timeout);
        false
    }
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
/// the file, so a fingerprint after a write matches the file's contents. An
/// empty slot or a device that doesn't answer is reported as given.
pub fn fake_disks(list: Vec<RawDisk>) -> Result<Vec<RawDisk>> {
    let mut out = Vec::new();
    for mut r in list {
        if let Some(path) = r.file.clone().filter(|_| r.answered() && r.media) {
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
            let text = std::fs::read_to_string(&path).with_context(|| format!("reading {path}"))?;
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
