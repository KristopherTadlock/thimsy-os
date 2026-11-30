//! Which drives are offered, how they are described, and the fingerprint
//! (plan 8.5, linux-cfw-flow 5.2, docs/sd-card-detection.md): only SD
//! cards (OA-61), and never a possible card hidden.

use crate::drives::{
    self, classify, Bus, Drive, DriveHost, Library, Needs, PciId, Probe, RawDisk, RawPartition,
    Target, UsbId,
};
use crate::error::{code_of, Code};
use crate::events::Reporter;
use anyhow::Result;
use std::cell::Cell;
use std::time::{Duration, Instant};

const GB: u64 = 1_000_000_000;

/// A disk with a FAT32 volume and a mount, on `bus`.
fn raw(bus: Bus, removable: bool, bytes: u64) -> RawDisk {
    RawDisk {
        vendor: "Vendor".into(),
        model: "Model".into(),
        serial: "S1".into(),
        removable_media: removable,
        table_id: "mbr:00000000".into(),
        partitions: vec![RawPartition {
            offset: 4 << 20,
            bytes: bytes.saturating_sub(4 << 20),
            filesystem: Some("fat32".into()),
            label: Some("NO NAME".into()),
        }],
        mounted: vec!["E:\\".into()],
        ..RawDisk::new("/dev/test", bus, bytes)
    }
}

/// A USB device `vid:pid` with removable media, named `vendor` `model`.
fn usb(vid: &str, pid: &str, vendor: &str, model: &str) -> RawDisk {
    RawDisk {
        vendor: vendor.into(),
        model: model.into(),
        usb: Some(UsbId {
            vid: vid.into(),
            pid: pid.into(),
            interface: format!("usb-{vid}-{pid}"),
            serial: String::new(),
        }),
        ..raw(Bus::Usb, true, 32 * GB)
    }
}

/// The same disk with nothing in it: an empty slot.
fn empty(mut r: RawDisk) -> RawDisk {
    r.media = false;
    r.bytes = 0;
    r.removable_media = false;
    r.table_id.clear();
    r.partitions.clear();
    r.mounted.clear();
    r
}

/// `r` listed on its own.
fn alone(r: &RawDisk, needs: Option<Needs>) -> Option<Drive> {
    classify(r, std::slice::from_ref(r), needs)
}

fn needs() -> Needs {
    Needs {
        min_bytes: 7 * GB,
        games_start: 2474 << 20,
    }
}

#[test]
fn a_card_in_an_sd_slot_is_offered() {
    let d = alone(&raw(Bus::Sd, true, 32 * GB), Some(needs())).unwrap();
    assert_eq!(d.kind, "sd");
    assert_eq!(d.reader, Some("sd_slot"));
    assert_eq!(d.confirm, "plain");
    assert_eq!(d.refused, None);
    assert!(d.media);
    assert_eq!(d.probe, "ok");
    assert_eq!(d.problem, None);
    assert_eq!(d.labels, ["NO NAME"]);
    assert_eq!(d.filesystems, ["fat32"]);
    assert_eq!(d.mounted, ["E:\\"]);
    assert_eq!(d.library, None);
    // A laptop's own slot, neither removable nor hot-plug, is a card's.
    let d = alone(&raw(Bus::Sd, false, 32 * GB), None).unwrap();
    assert_eq!(d.kind, "sd");
    // The host says the SD protocol (Windows BusTypeSd, macOS "Secure
    // Digital"), whatever bus it gives.
    let mut r = raw(Bus::Usb, false, 32 * GB);
    r.sd_proto = true;
    assert_eq!(alone(&r, None).unwrap().reader, Some("sd_protocol"));
}

#[test]
fn linux_mmc_cards_are_offered_and_emmc_never() {
    for (ty, reader) in [
        ("SD", Some("sd_protocol")),
        ("SDcombo", Some("sd_protocol")),
        ("", Some("sd_slot")),
    ] {
        let mut r = raw(Bus::Mmc, false, 32 * GB);
        r.mmc_type = ty.into();
        assert_eq!(alone(&r, None).map(|d| d.reader), Some(reader), "{ty:?}");
    }
    // Soldered-on eMMC, its boot areas, an SDIO card: never.
    for ty in ["MMC", "mmc", "SDIO"] {
        let mut r = raw(Bus::Mmc, false, 32 * GB);
        r.mmc_type = ty.into();
        assert!(alone(&r, None).is_none(), "{ty}");
    }
    for bus in [Bus::Mmc, Bus::Sd] {
        let mut r = raw(bus, false, 32 * GB);
        r.emmc = true;
        assert!(alone(&r, None).is_none(), "{bus:?}");
    }
    // An rtsx_usb reader: mmcblk over USB.
    let mut r = raw(Bus::Usb, true, 32 * GB);
    r.mmc_type = "SD".into();
    assert_eq!(alone(&r, None).unwrap().reader, Some("sd_protocol"));
}

#[test]
fn a_built_in_pcie_reader_is_offered_whatever_bus_it_reports() {
    // Windows calls a vendor driver's reader SCSI; Linux may call it PCIe.
    let pci = |vendor: &str, device: &str, class: &str| PciId {
        vendor: vendor.into(),
        device: device.into(),
        class: class.into(),
    };
    for (bus, id) in [
        (Bus::Scsi, pci("10EC", "525A", "ff00")),
        (Bus::Pcie, pci("10ec", "5261", "")),
        (Bus::Scsi, pci("1217", "8621", "")),
        (Bus::Scsi, pci("8086", "1234", "080501")),
        (Bus::Other, pci("17a0", "9755", "")),
    ] {
        let mut r = raw(bus, false, 32 * GB);
        r.pci = Some(id.clone());
        let d = alone(&r, None).unwrap_or_else(|| panic!("{bus:?} {id:?}"));
        assert_eq!((d.kind, d.reader), ("sd", Some("pci_reader")), "{id:?}");
        assert_eq!(d.confirm, "plain");
    }
    // A reader driver: Windows enumerators, Linux and macOS drivers.
    for (enumerator, driver) in [
        ("RTSPER", ""),
        ("o2sd", ""),
        ("SD", ""),
        ("", "rtsx_pci"),
        ("", "AppleSDXC"),
    ] {
        let mut r = raw(Bus::Scsi, false, 32 * GB);
        r.enumerator = enumerator.into();
        r.driver = driver.into();
        let d = alone(&r, None).unwrap();
        assert_eq!(d.reader, Some("reader_driver"), "{enumerator}{driver}");
    }
    // The same vendors' other controllers are no readers: a disk on a
    // JMicron SATA port or a Ricoh FireWire port.
    for (bus, id) in [
        (Bus::Sata, pci("197b", "2363", "0101")),
        (Bus::Firewire, pci("1180", "e832", "0c00")),
        (Bus::Sata, pci("10ec", "9210", "0106")),
    ] {
        let mut r = raw(bus, true, 32 * GB);
        r.pci = Some(id.clone());
        assert!(alone(&r, None).is_none(), "{id:?}");
    }
    // Plain SCSI or SATA drivers say nothing.
    let mut r = raw(Bus::Scsi, false, 32 * GB);
    r.enumerator = "SCSI".into();
    r.driver = "sd".into();
    assert!(alone(&r, None).is_none());
}

#[test]
fn a_usb_reader_that_is_identified_is_offered() {
    // By id: Genesys, Realtek, Transcend, Apple's built-in one, SanDisk
    // ImageMate. Upper case works as well.
    for (vid, pid) in [
        ("05e3", "0751"),
        ("0bda", "0158"),
        ("8564", "4000"),
        ("05AC", "8406"),
        ("0781", "b4b5"),
    ] {
        let d = alone(&usb(vid, pid, "Generic", "Mass Storage Device"), None).unwrap();
        assert_eq!((d.kind, d.reader), ("sd", Some("usb_id")), "{vid}:{pid}");
        let id = format!("{vid}:{pid}").to_ascii_lowercase();
        assert_eq!(d.usb_id, Some(id));
        assert_eq!(d.confirm, "plain");
    }
    // By name, even when it also says "Flash Disk".
    for (vendor, model) in [
        ("Generic-", "SD/MMC"),
        ("Generic", "USB SD Reader"),
        ("Anker", "USB 3.0 Card Reader"),
        ("UGREEN", "microSD Flash Disk"),
        ("SanDisk", "ImageMate"),
    ] {
        let d = alone(&usb("1234", "5678", vendor, model), None).unwrap();
        assert_eq!(d.reader, Some("name"), "{vendor} {model}");
    }
    // By its driver (Linux ums-realtek).
    let mut r = usb("1234", "5678", "Generic", "Mass Storage Device");
    r.driver = "ums-realtek".into();
    assert_eq!(alone(&r, None).unwrap().reader, Some("reader_driver"));
    // A UAS reader Windows puts under the SCSI enumerator: its USB device
    // says USB.
    let mut r = usb("0bda", "0316", "Realtek", "RTL9210B-CG");
    r.bus = Bus::Scsi;
    r.uas = true;
    assert_eq!(alone(&r, None).unwrap().reader, Some("usb_id"));
}

#[test]
fn a_usb_device_that_cant_be_told_is_listed_as_maybe() {
    // A nameless reader: no known id, no reader name, the card in.
    for (vendor, model) in [
        ("Generic", "Mass Storage Device"),
        ("Generic", "USB Flash Disk"),
        ("", ""),
        ("Generic", "STORAGE DEVICE"),
    ] {
        let d = alone(&usb("1234", "5678", vendor, model), Some(needs())).unwrap();
        assert_eq!(d.kind, "maybe", "{vendor} {model}");
        assert_eq!(d.reader, None);
        assert_eq!(d.confirm, "typed");
        assert_eq!(d.confirm_reason, Some("unsure"));
        assert_eq!(d.refused, None);
    }
    // A USB disk the host gives no USB ancestor for, removable media.
    let d = alone(&raw(Bus::Usb, true, 32 * GB), None).unwrap();
    assert_eq!(d.kind, "maybe");
    assert_eq!(d.usb_id, None);
    // A medium the device calls fixed: some readers report their card so.
    let mut r = usb("1234", "5678", "Generic", "Mass Storage Device");
    r.removable_media = false;
    assert_eq!(alone(&r, None).unwrap().kind, "maybe");
    r.vendor = "WD".into();
    r.model = "Elements 25A2".into();
    assert_eq!(alone(&r, None).unwrap().kind, "maybe");
}

#[test]
fn spinning_counts_only_when_the_device_says_so() {
    // Linux's sysfs `queue/rotational` is 1 for nearly every USB device,
    // readers and flash drives too, so no drive layer reports it: a
    // nameless reader with its card in stays listed.
    let mut r = usb("1234", "5678", "Generic", "Mass Storage Device");
    for spinning in [None, Some(false)] {
        r.spinning = spinning;
        assert_eq!(alone(&r, None).unwrap().kind, "maybe", "{spinning:?}");
    }
    // A rotation rate the device itself reports: a disk.
    r.spinning = Some(true);
    assert!(alone(&r, None).is_none());
}

#[test]
fn a_multi_slot_reader_lists_every_slot_with_the_empty_ones_refused() {
    // One reader, four slots (LUNs), the card in the second.
    let slot = |lun: u32, card: bool| {
        let mut r = usb("1234", "5678", "Generic", "STORAGE DEVICE");
        r.path = format!("/dev/sd{}", ["b", "c", "d", "e"][lun as usize]);
        r.slot = format!("1-2:1.0/host6/target6:0:0/6:0:0:{lun}");
        r.lun = Some(lun);
        if card {
            r
        } else {
            empty(r)
        }
    };
    let listing: Vec<RawDisk> = (0..4).map(|lun| slot(lun, lun == 1)).collect();
    let listed: Vec<Drive> = listing
        .iter()
        .map(|r| classify(r, &listing, Some(needs())).unwrap())
        .collect();
    for (lun, d) in listed.iter().enumerate() {
        assert_eq!(d.kind, "sd", "{lun}");
        assert_eq!(d.reader, Some("multi_slot"), "{lun}");
        assert_eq!(d.lun, Some(lun as u32));
        assert_eq!(d.confirm, "plain", "{lun}");
        if lun == 1 {
            assert!(d.media);
            assert_eq!(d.refused, None);
            assert_eq!(d.labels, ["NO NAME"]);
        } else {
            assert!(!d.media);
            assert_eq!(d.bytes, 0);
            assert_eq!(d.refused, Some("no_card"), "{lun}");
            assert!(d.labels.is_empty());
            assert_eq!(d.library, None);
        }
    }
    // A single-slot reader with no card: listed, so the user sees it.
    let reader = empty(usb("1234", "5678", "Generic", "Mass Storage Device"));
    let d = alone(&reader, Some(needs())).unwrap();
    assert_eq!((d.kind, d.reader), ("sd", Some("empty_slot")));
    assert_eq!(d.refused, Some("no_card"));
    // An empty slot isn't too small, however small 0 is.
    assert_ne!(d.refused, Some("too_small"));
    // Disks of other readers don't count as a second slot.
    let other = usb("1234", "5678", "Generic", "Mass Storage Device");
    let mut two = other.clone();
    two.path = "/dev/sdz".into();
    two.usb.as_mut().unwrap().interface = "usb-other".into();
    let listing = [other.clone(), two];
    assert_eq!(classify(&other, &listing, None).unwrap().kind, "maybe");
}

/// Two disks of one USB device: two slots (LUNs) under one interface.
fn two_luns(r: &RawDisk) -> Vec<RawDisk> {
    (0..2)
        .map(|lun| RawDisk {
            path: format!("/dev/lun{lun}"),
            lun: Some(lun),
            ..r.clone()
        })
        .collect()
}

#[test]
fn a_multi_bay_disk_dock_is_never_listed() {
    // Each bay is a slot under one USB interface, as a reader's are: the
    // bridge, a spinning disk or a disk's name says what it is first.
    let mut spins = usb("1234", "5678", "Generic", "Mass Storage Device");
    spins.spinning = Some(true);
    for r in [
        usb("152d", "0562", "JMicron", "Generic"),
        usb("174c", "55aa", "ASMedia", "ASM1153E"),
        usb("1234", "5678", "Generic", "External HDD"),
        spins,
    ] {
        let what = format!("{} {}", r.vendor, r.model);
        let listing = two_luns(&r);
        for d in &listing {
            assert!(classify(d, &listing, None).is_none(), "{what}");
        }
    }
    // Two slots of a flash drive: listed, but only as unsure.
    let listing = two_luns(&usb("0781", "5567", "SanDisk", "Cruzer Blade"));
    for d in &listing {
        assert_eq!(classify(d, &listing, None).unwrap().kind, "maybe");
    }
    // A name of both a reader and a disk: unsure, alone or not.
    let both = usb("1234", "5678", "Generic", "SATA + SD Card Reader");
    for listing in [vec![both.clone()], two_luns(&both)] {
        let d = classify(&listing[0], &listing, None).unwrap();
        assert_eq!(d.kind, "maybe");
    }
}

#[test]
fn a_device_that_doesnt_answer_is_listed_with_the_reason() {
    // What the host knew without asking it: a USB device.
    let mut r = RawDisk::new("/dev/sdb", Bus::Usb, 0);
    r.probe = Probe::Timeout;
    let d = alone(&r, Some(needs())).unwrap();
    assert_eq!(d.kind, "maybe");
    assert_eq!(d.probe, "timeout");
    assert_eq!(d.refused, Some("not_responding"));
    // The host gave no words: the app says why, from `probe`.
    assert_eq!(d.problem, None);
    r.probe = Probe::Error;
    r.problem = "The device is not ready".into();
    let d = alone(&r, None).unwrap();
    assert_eq!(d.refused, Some("not_responding"));
    assert_eq!(d.problem.as_deref(), Some("The device is not ready"));
    // A card in an SD slot that stopped answering: still the slot's.
    let mut r = raw(Bus::Sd, true, 32 * GB);
    r.probe = Probe::Timeout;
    r.read_only = true;
    let d = alone(&r, None).unwrap();
    assert_eq!(d.kind, "sd");
    assert_eq!(d.refused, Some("not_responding"));
    // An internal disk that hangs stays hidden.
    let mut r = raw(Bus::Nvme, false, 512 * GB);
    r.probe = Probe::Timeout;
    assert!(alone(&r, None).is_none());
}

#[test]
fn a_hung_device_never_holds_up_the_others() {
    use std::sync::atomic::{AtomicUsize, Ordering};
    use std::sync::Arc;
    let prober = drives::Prober::new();
    let hung = Arc::new(AtomicUsize::new(0));
    let slots = || {
        ["/dev/sda", "/dev/sdb", "/dev/sdc"]
            .iter()
            .map(|p| (p.to_string(), p.to_string()))
            .collect::<Vec<_>>()
    };
    let probe = {
        let hung = Arc::clone(&hung);
        move |path: String| {
            if path == "/dev/sdb" {
                hung.fetch_add(1, Ordering::SeqCst);
                std::thread::sleep(Duration::from_secs(5));
            }
            RawDisk {
                removable_media: true,
                ..RawDisk::new(path, Bus::Usb, 32 * GB)
            }
        }
    };
    let late = |path: &String| RawDisk {
        probe: Probe::Timeout,
        ..RawDisk::new(path.clone(), Bus::Usb, 0)
    };
    let start = Instant::now();
    let got = prober.run(slots(), Duration::from_millis(300), probe.clone(), late);
    assert!(start.elapsed() < Duration::from_secs(4));
    let paths: Vec<&str> = got.iter().map(|r| r.path.as_str()).collect();
    assert_eq!(paths, ["/dev/sda", "/dev/sdb", "/dev/sdc"]);
    assert!(got[0].answered() && got[2].answered());
    assert_eq!(got[1].probe, Probe::Timeout);
    // Listed with the others, refused, never dropped.
    let listed: Vec<Drive> = got.iter().filter_map(|r| classify(r, &got, None)).collect();
    assert_eq!(listed.len(), 3);
    assert_eq!(listed[1].refused, Some("not_responding"));
    // While it still hangs it isn't asked again.
    let again = prober.run(slots(), Duration::from_millis(300), probe, late);
    assert_eq!(again[1].probe, Probe::Timeout);
    assert!(again[0].answered());
    assert_eq!(hung.load(Ordering::SeqCst), 1);
}

/// Listings in turn, as a host whose reader gets a card.
struct Sequence {
    listings: Vec<Vec<RawDisk>>,
    at: Cell<usize>,
}

impl DriveHost for Sequence {
    fn disks(&self) -> Result<Vec<RawDisk>> {
        let i = self.at.get();
        self.at.set(i + 1);
        Ok(self.listings[i.min(self.listings.len() - 1)].clone())
    }
    fn open(&self, _: &RawDisk, _: &Reporter) -> Result<Box<dyn Target>> {
        anyhow::bail!("not opened in this test")
    }
    fn library_without_table(&self, _: &RawDisk, _: u64) -> Option<Library> {
        None
    }
    /// A change at every poll, then quiet: the watch settles and lists.
    fn wait_for_change(&self, timeout: Duration) -> bool {
        timeout == drives::POLL
    }
}

#[test]
fn a_card_put_in_after_the_list_opened_shows_up() {
    // A nameless reader, plugged in empty; then the card goes in.
    let reader = empty(usb("1234", "5678", "Generic", "Mass Storage Device"));
    let card = usb("1234", "5678", "Generic", "Mass Storage Device");
    let host = Sequence {
        listings: vec![
            vec![],
            vec![reader.clone()],
            vec![reader],
            vec![card.clone()],
            vec![card],
        ],
        at: Cell::new(0),
    };
    let mut seen: Vec<Vec<Drive>> = Vec::new();
    drives::watch(&host, Some(needs()), &mut |d: &[Drive]| {
        seen.push(d.to_vec());
        seen.len() < 3
    })
    .unwrap();
    // Nothing; the reader with no card; the card. The unchanged listing in
    // between isn't sent again.
    assert_eq!(seen.len(), 3);
    assert_eq!(host.at.get(), 4);
    assert!(seen[0].is_empty());
    assert_eq!(seen[1][0].refused, Some("no_card"));
    assert_eq!(seen[1][0].kind, "sd");
    let d = &seen[2][0];
    assert_eq!(d.id, seen[1][0].id);
    assert_ne!(d.fingerprint, seen[1][0].fingerprint);
    assert!(d.media);
    assert_eq!(d.refused, None);
    // Once the card is in, nothing in this listing shows it is a reader:
    // the rules use one listing only, as card-write's check does.
    assert_eq!(d.kind, "maybe");
    assert_eq!(d.confirm, "typed");
}

#[test]
fn usb_flash_drives_that_say_so_are_never_listed() {
    // Cruzer Blade, Ultra Fit, DataTraveler, JetFlash; udisks' thumb flag.
    for r in [
        usb("0781", "5567", "SanDisk", "Cruzer Blade"),
        usb("0781", "5583", "SanDisk", "Ultra Fit"),
        usb("1234", "5678", "Kingston", "DataTraveler 3.0"),
        usb("1234", "5678", "JetFlash", "Transcend 32GB"),
    ] {
        assert!(alone(&r, None).is_none(), "{} {}", r.vendor, r.model);
    }
    let mut r = usb("1234", "5678", "Generic", "Mass Storage Device");
    r.thumb = true;
    assert!(alone(&r, None).is_none());
    // A SanDisk Extreme that reports a fixed medium: known by its id.
    let mut r = usb("0781", "5580", "SanDisk", "Extreme");
    r.removable_media = false;
    assert!(alone(&r, None).is_none());
}

#[test]
fn usb_disks_are_never_listed() {
    for r in [
        // A SATA SSD on JMicron, an NVMe enclosure on RTL9210.
        usb("152d", "0578", "JMicron", "Tech"),
        usb("0bda", "9210", "Realtek", "RTL9210"),
        // A Samsung T7 and other names that say a disk.
        usb("04e8", "4001", "Samsung", "PSSD T7"),
        usb("1234", "5678", "Generic", "External HDD"),
        usb("1234", "5678", "Generic", "SATA Bridge"),
    ] {
        assert!(alone(&r, None).is_none(), "{} {}", r.vendor, r.model);
    }
    // A rotation rate the device itself reports.
    let mut r = usb("1234", "5678", "WD", "Elements 25A2");
    r.spinning = Some(true);
    assert!(alone(&r, None).is_none());
}

#[test]
fn internal_and_other_bus_disks_are_never_listed() {
    // Windows calls a desktop's second SATA disk hot-pluggable when its
    // port has hot-plug on; eSATA, Thunderbolt and FireWire disks are
    // external but no cards (OA-61).
    for bus in [
        Bus::Nvme,
        Bus::Sata,
        Bus::Sas,
        Bus::Scsi,
        Bus::Ata,
        Bus::Raid,
        Bus::Pcie,
        Bus::Thunderbolt,
        Bus::Firewire,
        Bus::Other,
    ] {
        for removable in [false, true] {
            let r = raw(bus, removable, 64 * GB);
            let what = format!("{bus:?} {removable}");
            assert!(alone(&r, None).is_none(), "{what}");
            assert!(alone(&empty(r), None).is_none(), "{what} empty");
        }
    }
    // A built-in reader on a driver no table knows still names itself:
    // listed as unsure, with its card in or empty.
    for bus in [Bus::Scsi, Bus::Pcie, Bus::Other] {
        let mut r = raw(bus, true, 64 * GB);
        r.model = "SD Card Reader".into();
        assert_eq!(alone(&r, None).map(|d| d.kind), Some("maybe"), "{bus:?}");
        let d = alone(&empty(r.clone()), None).unwrap();
        assert_eq!((d.kind, d.refused), ("maybe", Some("no_card")));
        // Not with a fixed medium, nor with a disk's name too.
        r.removable_media = false;
        assert!(alone(&r, None).is_none(), "{bus:?} fixed");
        r.removable_media = true;
        r.model = "HDD and SD Card Reader".into();
        assert!(alone(&r, None).is_none(), "{bus:?} disk");
    }
}

#[test]
fn virtual_disks_are_never_listed() {
    for bus in [Bus::Sd, Bus::Usb] {
        let mut r = usb("0bda", "0158", "Generic", "SD/MMC");
        r.bus = bus;
        r.virtual_disk = true;
        assert!(alone(&r, None).is_none(), "{bus:?}");
    }
    assert!(alone(&raw(Bus::Virtual, true, GB), None).is_none());
}

#[test]
fn a_card_running_the_system_is_listed_and_refused() {
    // OA-65 item 2: a computer started from its SD card shows that card,
    // refused, never hidden; first of the reasons, whatever else is true.
    for bus in [Bus::Sd, Bus::Usb] {
        let mut r = usb("0bda", "0158", "Generic", "SD/MMC");
        r.bus = bus;
        r.system = true;
        let d = alone(&r, Some(needs())).unwrap();
        assert_eq!((d.kind, d.refused), ("sd", Some("system")), "{bus:?}");
        r.read_only = true;
        r.bytes = 4 * GB;
        assert_eq!(alone(&r, Some(needs())).unwrap().refused, Some("system"));
        // Without a device too.
        assert_eq!(alone(&r, None).unwrap().refused, Some("system"));
    }
    // An unsure USB device that holds the system: listed, refused.
    let mut r = usb("1234", "5678", "Generic", "Mass Storage Device");
    r.system = true;
    let d = alone(&r, None).unwrap();
    assert_eq!((d.kind, d.refused), ("maybe", Some("system")));
    // The flag never makes a card of a disk: the computer's own disks and
    // eMMC stay out of the list.
    for bus in [Bus::Sata, Bus::Nvme] {
        let mut r = raw(bus, false, 512 * GB);
        r.system = true;
        assert!(alone(&r, None).is_none(), "{bus:?}");
    }
    let mut r = raw(Bus::Mmc, false, 32 * GB);
    r.emmc = true;
    r.system = true;
    assert!(alone(&r, None).is_none());
}

#[test]
fn over_512_gb_needs_typed() {
    for (gb, typed) in [(2000, true), (1000, true), (512, false), (2, false)] {
        let d = alone(&raw(Bus::Sd, true, gb * GB), None).unwrap();
        assert_eq!(d.confirm == "typed", typed, "{gb}");
        assert_eq!(d.confirm_reason, typed.then_some("large"), "{gb}");
    }
    // An unsure drive says why it is typed: unsure first.
    let mut r = usb("1234", "5678", "Generic", "Mass Storage Device");
    r.bytes = 1000 * GB;
    assert_eq!(alone(&r, None).unwrap().confirm_reason, Some("unsure"));
}

#[test]
fn foreign_filesystems_need_typed() {
    for fs in ["NTFS", "apfs", "hfs+", "ext4", "BitLocker"] {
        let mut r = raw(Bus::Sd, true, 32 * GB);
        r.partitions[0].filesystem = Some(fs.into());
        let d = alone(&r, None).unwrap();
        assert_eq!(d.confirm_reason, Some("filesystems"), "{fs}");
    }
}

#[test]
fn read_only_and_too_small_are_refused() {
    let mut r = raw(Bus::Sd, true, 32 * GB);
    r.read_only = true;
    assert_eq!(alone(&r, Some(needs())).unwrap().refused, Some("read_only"));
    let r = raw(Bus::Sd, true, 4 * GB);
    assert_eq!(alone(&r, Some(needs())).unwrap().refused, Some("too_small"));
    // Without a device, size isn't judged.
    assert_eq!(alone(&r, None).unwrap().refused, None);
}

#[test]
fn library_at_games_start() {
    let mut r = raw(Bus::Sd, true, 32 * GB);
    r.partitions.push(RawPartition {
        offset: 2474 << 20,
        bytes: 29 * GB,
        filesystem: Some("exfat".into()),
        label: Some("THIMSY".into()),
    });
    let d = alone(&r, Some(needs())).unwrap();
    let lib = d.library.unwrap();
    assert_eq!(lib.offset, 2474 << 20);
    assert_eq!(lib.label.as_deref(), Some("THIMSY"));
    // Not at another offset, and not a FAT32 there.
    r.partitions[1].offset = 2475 << 20;
    assert!(alone(&r, Some(needs())).unwrap().library.is_none());
    r.partitions[1].offset = 2474 << 20;
    r.partitions[1].filesystem = Some("fat32".into());
    assert!(alone(&r, Some(needs())).unwrap().library.is_none());
}

#[test]
fn fingerprint_stable_and_changes_per_field() {
    let base = raw(Bus::Sd, true, 32 * GB);
    let fp = |r: &RawDisk| alone(r, None).unwrap().fingerprint;
    assert_eq!(fp(&base), fp(&base.clone()));
    let changes: Vec<Box<dyn Fn(&mut RawDisk)>> = vec![
        Box::new(|r| r.path = "/dev/other".into()),
        Box::new(|r| r.bus = Bus::Usb),
        Box::new(|r| r.vendor = "X".into()),
        Box::new(|r| r.model = "X".into()),
        Box::new(|r| r.serial = "X".into()),
        Box::new(|r| r.bytes += 512),
        Box::new(|r| r.sector_bytes = 4096),
        Box::new(|r| r.table_id = "mbr:00000001".into()),
        Box::new(|r| r.partitions[0].offset += 512),
    ];
    for (i, change) in changes.iter().enumerate() {
        let mut r = base.clone();
        change(&mut r);
        assert_ne!(fp(&r), fp(&base), "change {i}");
    }
    // A label, a mount point or the slot's key isn't part of it.
    let mut r = base.clone();
    r.partitions[0].label = Some("OTHER".into());
    r.mounted.clear();
    r.slot = "elsewhere".into();
    assert_eq!(fp(&r), fp(&base));
}

#[test]
fn raw_disks_read_from_json_with_their_defaults() {
    // What THIMSY_TEST_DRIVES and every drive layer give.
    let r: RawDisk = serde_json::from_str(
        r#"{"path":"/dev/sdb","bus":"usb","bytes":0,"media":false,
            "usb":{"vid":"0bda","pid":"0158","interface":"1-2:1.0"},"lun":1}"#,
    )
    .unwrap();
    assert!(!r.media);
    assert_eq!(r.probe, Probe::Ok);
    assert_eq!(r.sector_bytes, 512);
    assert_eq!(r.lun, Some(1));
    let r: RawDisk =
        serde_json::from_str(r#"{"path":"/dev/sdb","bus":"usb","bytes":5,"probe":"timeout"}"#)
            .unwrap();
    assert!(r.media);
    assert_eq!(r.probe, Probe::Timeout);
    // The removed fields are refused, as any unknown one.
    // `rotational` was sysfs's, which says so for nearly every USB device.
    for old in [
        r#""card_reader":true"#,
        r#""hotplug":true"#,
        r#""rotational":true"#,
    ] {
        let text = format!(r#"{{"path":"/dev/sdb","bus":"usb","bytes":5,{old}}}"#);
        assert!(serde_json::from_str::<RawDisk>(&text).is_err(), "{old}");
    }
}

#[test]
fn system_without_a_drive_layer_is_unsupported_host() {
    drives::test::DISKS.with(|d| *d.borrow_mut() = None);
    let err = drives::System.disks().unwrap_err();
    assert_eq!(code_of(&err).0, Code::UnsupportedHost);
}

#[test]
fn fake_drives_read_their_table_from_the_file() {
    let dir = tempfile::tempdir().unwrap();
    let file = super::linux::blank_card(dir.path(), "card.img", 16 << 20);
    let r = super::linux::disk(&file, 16 << 20);
    drives::test::DISKS.with(|d| *d.borrow_mut() = Some(vec![r.clone()]));
    let listed = drives::list(&drives::System, None).unwrap();
    drives::test::DISKS.with(|d| *d.borrow_mut() = None);
    assert_eq!(listed.len(), 1);
    assert_eq!(listed[0].kind, "sd");
    assert!(listed[0].partitions.is_empty());
    // A blank card's fingerprint: no table.
    let blank = drives::fingerprint(&r, &crate::gpt::Summary::default());
    assert_eq!(listed[0].fingerprint, blank);
}

#[test]
fn a_fake_empty_slot_is_listed_without_its_file() {
    // The file isn't there: an empty slot is never read.
    let dir = tempfile::tempdir().unwrap();
    let mut r = empty(usb("0bda", "0158", "Generic", "SD/MMC"));
    r.file = Some(dir.path().join("missing.img"));
    let listed = listed_alone(&r, Some(needs()));
    assert_eq!(listed.len(), 1);
    assert_eq!(listed[0].refused, Some("no_card"));
}

/// What [`drives::System`] lists for `r` (a fake drive) with `needs`.
fn listed_alone(r: &RawDisk, needs: Option<Needs>) -> Vec<drives::Drive> {
    drives::test::DISKS.with(|d| *d.borrow_mut() = Some(vec![r.clone()]));
    let listed = drives::list(&drives::System, needs);
    drives::test::DISKS.with(|d| *d.borrow_mut() = None);
    listed.unwrap()
}

#[test]
fn a_card_with_no_table_shows_the_games_drive_its_exfat_still_holds() {
    use super::linux::{blank_card, disk, label_games_drive, used_card, wipe_tables, MIB};
    let dir = tempfile::tempdir().unwrap();
    let (bytes, games) = (16 * MIB, 9 * MIB);
    let needs = Needs {
        min_bytes: bytes,
        games_start: games,
    };
    // A keep-mode write that stopped after its wipe: no table, the games
    // drive whole.
    let file = blank_card(dir.path(), "card.img", bytes);
    used_card(&file, bytes, games, true);
    label_games_drive(&file, bytes, games, "THIMSY");
    wipe_tables(&file, bytes);
    let r = disk(&file, bytes);
    let d = listed_alone(&r, Some(needs)).remove(0);
    assert!(d.partitions.is_empty());
    assert_eq!(
        d.library,
        Some(drives::Library {
            offset: games,
            bytes: bytes - MIB - games,
            label: Some("THIMSY".into()),
        })
    );
    // The fingerprint is a card's with no table: the games drive isn't in it.
    let no_table = drives::fingerprint(&r, &crate::gpt::Summary::default());
    assert_eq!(d.fingerprint, no_table);
    // Without a device there is no games start to look at.
    assert_eq!(listed_alone(&r, None)[0].library, None);
    // An exFAT without its up-case table is no games drive.
    let half = blank_card(dir.path(), "half.img", bytes);
    used_card(&half, bytes, games, false);
    wipe_tables(&half, bytes);
    let listed = listed_alone(&disk(&half, bytes), Some(needs));
    assert_eq!(listed[0].library, None);
    // Nor is a blank card.
    let blank = blank_card(dir.path(), "blank.img", bytes);
    let listed = listed_alone(&disk(&blank, bytes), Some(needs));
    assert_eq!(listed[0].library, None);
}
