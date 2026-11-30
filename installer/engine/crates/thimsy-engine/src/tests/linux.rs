//! Fixtures for the Thimsy Linux card tests: the small cards file in
//! `data/linux-cards.json`, a built copy of it whose parts and firmware are
//! real files behind `file://` addresses, fake drives backed by regular
//! files, and targets that record or fail on purpose.

use crate::drives::{self, Bus, DriveHost, FileTarget, Library, RawDisk, RawPartition, Target};
use crate::error::{Code, EngineError};
use crate::events::{MemorySink, Reporter};
use crate::linuxcat::{self, Cards};
use crate::util::sha256_hex;
use anyhow::Result;
use std::cell::RefCell;
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::Arc;

pub const FIXTURE: &str = include_str!("data/linux-cards.json");
/// The fixture's installable device.
pub const DEVICE: &str = "test-arc-d";
/// A card big enough for it (its `min_bytes`).
pub const CARD_BYTES: u64 = 16 << 20;
pub const MIB: u64 = 1 << 20;

pub fn fixture() -> Cards {
    linuxcat::parse(FIXTURE.as_bytes()).unwrap()
}

/// The fixture as JSON, to change before parsing it.
pub fn fixture_json() -> serde_json::Value {
    serde_json::from_str(FIXTURE).unwrap()
}

pub fn parse_value(v: &serde_json::Value) -> Result<Cards> {
    linuxcat::parse(serde_json::to_string(v).unwrap().as_bytes())
}

pub fn reporter() -> (Reporter, Arc<MemorySink>) {
    let sink = Arc::new(MemorySink::default());
    (Reporter::new(sink.clone()), sink)
}

/// Deterministic bytes, with every third 4 KiB block zero (holes a bmap
/// leaves out).
pub fn pattern(len: usize, seed: u32) -> Vec<u8> {
    let mut x = seed.wrapping_mul(2_654_435_761) | 1;
    let mut v = Vec::with_capacity(len);
    for i in 0..len {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        v.push(if (i / 4096) % 3 == 2 {
            0
        } else {
            (x as u8) | 1
        });
    }
    v
}

/// A bmap 2.0 of `image`: every 4 KiB block that isn't all zero.
pub fn bmap_xml(image: &[u8]) -> String {
    let bs = 4096usize;
    let blocks = image.len().div_ceil(bs);
    let mapped: Vec<bool> = (0..blocks)
        .map(|b| image[b * bs..((b + 1) * bs).min(image.len())].iter().any(|&x| x != 0))
        .collect();
    let mut ranges = String::new();
    let mut count = 0;
    let mut b = 0;
    while b < blocks {
        if !mapped[b] {
            b += 1;
            continue;
        }
        let first = b;
        while b < blocks && mapped[b] {
            b += 1;
        }
        let last = b - 1;
        count += last - first + 1;
        let bytes = &image[first * bs..((last + 1) * bs).min(image.len())];
        let text = if first == last {
            format!("{first}")
        } else {
            format!("{first}-{last}")
        };
        ranges.push_str(&format!(
            "        <Range chksum=\"{}\"> {text} </Range>\n",
            sha256_hex(bytes)
        ));
    }
    format!(
        "<?xml version=\"1.0\" ?>\n<bmap version=\"2.0\">\n    <ImageSize> {} </ImageSize>\n    <BlockSize> {bs} </BlockSize>\n    <BlocksCount> {blocks} </BlocksCount>\n    <MappedBlocksCount> {count} </MappedBlocksCount>\n    <ChecksumType> sha256 </ChecksumType>\n    <BmapFileChecksum> {} </BmapFileChecksum>\n    <BlockMap>\n{ranges}    </BlockMap>\n</bmap>\n",
        image.len(),
        "0".repeat(64)
    )
}

pub fn file_url(p: &Path) -> String {
    format!("file://{}", p.display())
}

/// The fixture with real parts and firmware files in `dir`.
pub struct Built {
    pub dir: tempfile::TempDir,
    pub cards: Cards,
    /// Part name to its decompressed image.
    pub images: BTreeMap<String, Vec<u8>>,
    /// Firmware path to its contents.
    pub firmware: BTreeMap<String, Vec<u8>>,
}

impl Built {
    /// Where a part's compressed file is.
    pub fn part_file(&self, name: &str) -> PathBuf {
        let p = self.cards.parts.iter().find(|p| p.name == name).unwrap();
        self.dir.path().join(&p.file)
    }
}

pub fn build() -> Built {
    let dir = tempfile::tempdir().unwrap();
    let mut cards = fixture();
    let mut images = BTreeMap::new();
    let mut renamed = BTreeMap::new();
    for (i, part) in cards.parts.iter_mut().enumerate() {
        let image = pattern(part.image_bytes as usize, i as u32 + 1);
        let zst = zstd::encode_all(&image[..], 3).unwrap();
        let bmap = bmap_xml(&image);
        let zpath = dir.path().join(&part.file);
        let bpath = dir.path().join(&part.bmap.file);
        std::fs::write(&zpath, &zst).unwrap();
        std::fs::write(&bpath, bmap.as_bytes()).unwrap();
        let new = sha256_hex(&zst);
        renamed.insert(part.sha256.clone(), new.clone());
        part.bytes = zst.len() as u64;
        part.sha256 = new;
        part.image_sha256 = sha256_hex(&image);
        part.urls = vec![file_url(&zpath)];
        part.bmap.bytes = bmap.len() as u64;
        part.bmap.sha256 = sha256_hex(bmap.as_bytes());
        part.bmap.urls = vec![file_url(&bpath)];
        images.insert(part.name.clone(), image);
    }
    for d in cards.devices.iter_mut() {
        if let Some(c) = d.card.as_mut() {
            for sha in c.parts.values_mut() {
                if let Some(n) = renamed.get(sha) {
                    *sha = n.clone();
                }
            }
        }
    }
    let mut firmware = BTreeMap::new();
    let mut contents: BTreeMap<String, Vec<u8>> = BTreeMap::new();
    let d = cards.devices.iter_mut().find(|d| d.id == DEVICE).unwrap();
    let packs = d.packs.iter_mut().flat_map(|p| p.firmware.iter_mut());
    for (i, f) in d.firmware.iter_mut().chain(packs).enumerate() {
        let data = contents
            .entry(f.sha256.clone())
            .or_insert_with(|| pattern(f.bytes as usize, 100 + i as u32))
            .clone();
        let file = dir.path().join(format!("fw-{i}.bin"));
        std::fs::write(&file, &data).unwrap();
        f.sha256 = sha256_hex(&data);
        f.bytes = data.len() as u64;
        if f.link_to.is_none() {
            f.urls = vec![file_url(&file)];
        }
        firmware.insert(f.path.clone(), data);
    }
    cards.check().unwrap();
    Built {
        dir,
        cards,
        images,
        firmware,
    }
}

/// A blank card file of `bytes`.
pub fn blank_card(dir: &Path, name: &str, bytes: u64) -> PathBuf {
    let p = dir.join(name);
    let f = std::fs::File::create(&p).unwrap();
    f.set_len(bytes).unwrap();
    p
}

/// A card in an SD card reader, backed by `file`. Its path is the same for
/// one file and differs between files (every test has its own folder), so
/// tests running at once never share a drive lock.
pub fn disk(file: &Path, bytes: u64) -> RawDisk {
    let id = &sha256_hex(file.to_string_lossy().as_bytes())[..12];
    RawDisk {
        path: format!(
            "/dev/fake-{id}-{}",
            file.file_name().unwrap().to_string_lossy()
        ),
        bus: Bus::Sd,
        vendor: "Generic".into(),
        model: "SD card".into(),
        serial: "0001".into(),
        bytes,
        sector_bytes: 512,
        read_only: false,
        removable_media: true,
        hotplug: true,
        card_reader: true,
        system: false,
        virtual_disk: false,
        table_id: String::new(),
        partitions: Vec::new(),
        mounted: Vec::new(),
        file: Some(file.to_path_buf()),
    }
}

/// What a recording target saw, in order.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Op {
    Write(u64, u64),
    Read(u64, u64),
    Flush,
    Eject,
}

#[derive(Debug, Clone, Default)]
pub struct Log(pub Rc<RefCell<Vec<Op>>>);

impl Log {
    pub fn ops(&self) -> Vec<Op> {
        self.0.borrow().clone()
    }
    pub fn writes(&self) -> Vec<(u64, u64)> {
        self.ops()
            .into_iter()
            .filter_map(|o| match o {
                Op::Write(a, n) => Some((a, n)),
                _ => None,
            })
            .collect()
    }
    pub fn reads(&self) -> Vec<(u64, u64)> {
        self.ops()
            .into_iter()
            .filter_map(|o| match o {
                Op::Read(a, n) => Some((a, n)),
                _ => None,
            })
            .collect()
    }
}

/// How the test host's targets misbehave.
#[derive(Debug, Clone, Copy, Default)]
pub struct Faults {
    /// Writes and reads wrap around above this many bytes (a fake card).
    pub wraps_at: Option<u64>,
    /// Reads covering this offset come back with that byte flipped.
    pub flip_at: Option<u64>,
    /// Writes covering this offset fail (the card stops answering).
    pub fail_write_at: Option<u64>,
    /// Reads covering this offset fail.
    pub fail_read_at: Option<u64>,
    /// The open handle says the card is read-only.
    pub read_only: bool,
    pub eject_fails: bool,
    /// The open handle's sector size (512 when not set).
    pub sector_bytes: Option<u64>,
}

/// Whether `[offset, offset + len)` covers `at`.
fn covers(at: Option<u64>, offset: u64, len: usize) -> bool {
    at.is_some_and(|f| (offset..offset + len as u64).contains(&f))
}

pub struct Faulty {
    inner: FileTarget,
    size: u64,
    log: Log,
    faults: Faults,
}

impl Faulty {
    fn map(&self, offset: u64) -> u64 {
        match self.faults.wraps_at {
            Some(real) => offset % real,
            None => offset,
        }
    }
}

impl Target for Faulty {
    fn size(&self) -> u64 {
        self.size
    }
    fn sector_bytes(&self) -> u64 {
        self.faults.sector_bytes.unwrap_or(512)
    }
    fn read_only(&self) -> bool {
        self.faults.read_only
    }
    fn write_at(&mut self, offset: u64, data: &[u8]) -> Result<()> {
        self.log.0.borrow_mut().push(Op::Write(offset, data.len() as u64));
        if covers(self.faults.fail_write_at, offset, data.len()) {
            anyhow::bail!("the card stopped answering a write (test)");
        }
        let mut done = 0usize;
        while done < data.len() {
            let at = self.map(offset + done as u64);
            let room = match self.faults.wraps_at {
                Some(real) => (real - at) as usize,
                None => data.len() - done,
            };
            let n = room.min(data.len() - done);
            self.inner.write_at(at, &data[done..done + n])?;
            done += n;
        }
        Ok(())
    }
    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> Result<()> {
        self.log.0.borrow_mut().push(Op::Read(offset, buf.len() as u64));
        if covers(self.faults.fail_read_at, offset, buf.len()) {
            anyhow::bail!("the card stopped answering a read (test)");
        }
        let mut done = 0usize;
        let len = buf.len();
        while done < len {
            let at = self.map(offset + done as u64);
            let room = match self.faults.wraps_at {
                Some(real) => (real - at) as usize,
                None => len - done,
            };
            let n = room.min(len - done);
            self.inner.read_at(at, &mut buf[done..done + n])?;
            done += n;
        }
        if let Some(f) = self.faults.flip_at {
            if (offset..offset + len as u64).contains(&f) {
                buf[(f - offset) as usize] ^= 0xFF;
            }
        }
        Ok(())
    }
    fn flush(&mut self) -> Result<()> {
        self.log.0.borrow_mut().push(Op::Flush);
        self.inner.flush()
    }
    fn eject(&mut self) -> Result<()> {
        self.log.0.borrow_mut().push(Op::Eject);
        if self.faults.eject_fails {
            anyhow::bail!("the card is busy (test)");
        }
        Ok(())
    }
}

/// A drive host over fake disks, recording what its targets do.
pub struct Host {
    pub disks: Vec<RawDisk>,
    pub log: Log,
    pub faults: Faults,
    pub decline: bool,
    pub opened: RefCell<u32>,
}

impl Host {
    pub fn new(disks: Vec<RawDisk>) -> Host {
        Host {
            disks,
            log: Log::default(),
            faults: Faults::default(),
            decline: false,
            opened: RefCell::new(0),
        }
    }
}

impl DriveHost for Host {
    fn disks(&self) -> Result<Vec<RawDisk>> {
        drives::fake_disks(self.disks.clone())
    }
    fn open(&self, raw: &RawDisk, rep: &Reporter) -> Result<Box<dyn Target>> {
        drives::ask_permission(rep);
        if self.decline {
            return Err(EngineError::new(Code::ElevationDeclined, "declined (test)").into());
        }
        *self.opened.borrow_mut() += 1;
        let inner = FileTarget::open(raw.file.as_ref().unwrap(), raw.bytes, 512)?;
        Ok(Box::new(Faulty {
            inner,
            size: raw.bytes,
            log: self.log.clone(),
            faults: self.faults,
        }))
    }
    /// Read straight from the file: not a write's handle, so nothing is
    /// recorded.
    fn library_without_table(&self, raw: &RawDisk, games_start: u64) -> Option<Library> {
        let file = raw.file.as_ref()?;
        let mut t = FileTarget::open_read(file, raw.bytes, raw.sector_bytes as u64).ok()?;
        drives::library_in(&mut t, games_start)
    }
}

/// The drive `raw` as listed for the fixture's device.
pub fn listed(host: &Host, raw: &RawDisk, cards: &Cards) -> drives::Drive {
    let d = cards.device(DEVICE).unwrap();
    let needs = drives::Needs {
        min_bytes: d.card.as_ref().unwrap().min_bytes,
        games_start: cards.layout_of(d).unwrap().games_start,
    };
    drives::list(host, true, Some(needs))
        .unwrap()
        .into_iter()
        .find(|x| x.path == raw.path)
        .unwrap()
}

/// Write options for the fixture's device on `drive`.
pub fn write_opts(
    drive: &drives::Drive,
    library: crate::cardwrite::LibraryChoice,
) -> crate::cardwrite::WriteOptions {
    crate::cardwrite::WriteOptions {
        device: DEVICE.into(),
        drive: drive.path.clone(),
        fingerprint: drive.fingerprint.clone(),
        library,
        packs: Vec::new(),
        keep_in: None,
        verify: true,
        dry_run: false,
        confirm_size: None,
    }
}

/// Makes `file` look like a used Thimsy card (D60 ran on it): a GPT over
/// the whole card with a games entry at `games_start`, and a complete
/// exFAT there (or one without its up-case table).
pub fn used_card(file: &Path, bytes: u64, games_start: u64, complete: bool) {
    use crate::gpt::{Entry, Guid, Spec, Table};
    let ss = 512;
    let mut t = FileTarget::open(file, bytes, ss).unwrap();
    let table = Table {
        disk_guid: Guid::random().unwrap(),
        entries: vec![
            Entry {
                name: "info".into(),
                type_guid: Guid::parse("8DA63339-0007-60C0-C436-083AC8230908").unwrap(),
                guid: Guid::random().unwrap(),
                first_lba: 6 * MIB / ss,
                last_lba: 7 * MIB / ss - 1,
            },
            Entry {
                name: "games".into(),
                type_guid: Guid::parse("EBD0A0A2-B9E5-4433-87C0-68B6B72699C7").unwrap(),
                guid: Guid::random().unwrap(),
                first_lba: games_start / ss,
                last_lba: (bytes - MIB) / ss - 1,
            },
        ],
    };
    let built = crate::gpt::build(
        &table,
        &Spec {
            disk_bytes: bytes,
            sector: ss,
            raw_end: 0,
        },
    )
    .unwrap();
    t.write_at(0, &built.primary).unwrap();
    t.write_at(built.backup_offset, &built.backup).unwrap();
    let mut bs = vec![0u8; 512];
    bs[3..11].copy_from_slice(b"EXFAT   ");
    bs[72..80].copy_from_slice(&((bytes - MIB - games_start) / ss).to_le_bytes());
    bs[88..92].copy_from_slice(&64u32.to_le_bytes());
    bs[96..100].copy_from_slice(&2u32.to_le_bytes());
    bs[108] = 9;
    bs[109] = 3;
    bs[510] = 0x55;
    bs[511] = 0xAA;
    t.write_at(games_start, &bs).unwrap();
    let mut root = vec![0u8; 4096];
    root[0] = 0x83; // the volume label
    root[32] = 0x81; // the allocation bitmap
    if complete {
        root[64] = 0x82; // the up-case table
    }
    t.write_at(games_start + 64 * 512, &root).unwrap();
    t.flush().unwrap();
}

/// Writes the volume label `label` into the root folder of the exFAT that
/// [`used_card`] made at `games_start`.
pub fn label_games_drive(file: &Path, bytes: u64, games_start: u64, label: &str) {
    let mut t = FileTarget::open(file, bytes, 512).unwrap();
    let mut entry = vec![0u8; 32];
    entry[0] = 0x83;
    let units: Vec<u16> = label.encode_utf16().collect();
    entry[1] = units.len() as u8;
    for (i, u) in units.iter().enumerate() {
        entry[2 + 2 * i..4 + 2 * i].copy_from_slice(&u.to_le_bytes());
    }
    // The label is the root folder's first entry; the sector holds the
    // bitmap's and up-case table's entries after it.
    let mut sector = vec![0u8; 512];
    t.read_at(games_start + 64 * 512, &mut sector).unwrap();
    sector[..32].copy_from_slice(&entry);
    t.write_at(games_start + 64 * 512, &sector).unwrap();
    t.flush().unwrap();
}

/// Zeroes the first MiB and the last 33 sectors of `file`: the card as a
/// keep-mode write leaves it once it has wiped the old tables (its games
/// drive untouched).
pub fn wipe_tables(file: &Path, bytes: u64) {
    let mut t = FileTarget::open(file, bytes, 512).unwrap();
    t.write_at(0, &vec![0u8; MIB as usize]).unwrap();
    t.write_at(bytes - 33 * 512, &vec![0u8; 33 * 512]).unwrap();
    t.flush().unwrap();
}

/// A raw disk for a used card, its games drive reported as exFAT.
pub fn used_disk(file: &Path, bytes: u64, games_start: u64) -> RawDisk {
    let mut r = disk(file, bytes);
    r.partitions = vec![RawPartition {
        offset: games_start,
        bytes: bytes - MIB - games_start,
        filesystem: Some("exfat".into()),
        label: Some("THIMSY".into()),
    }];
    r
}

/// Reads `len` bytes of `file` at `offset`.
pub fn read_file(file: &Path, offset: u64, len: usize) -> Vec<u8> {
    let mut f = std::fs::File::open(file).unwrap();
    crate::util::read_at(&mut f, offset, len).unwrap()
}
