//! The Thimsy Linux cards file: the release's catalog of Linux devices, each
//! with its card parts, its layout, its boot facts and its firmware list,
//! every file pinned by size and sha256 (DEVICE-CATALOG 4.5, written by the
//! fork's `tools/catalog.py lock`). The engine only reads it.
//!
//! The installer uses the copy bundled into it at build time
//! (`installer/catalog/linux/cards.json`), or one given with `--cards FILE`.
//! A downloaded copy is a catalog (it adds devices and names the URLs every
//! byte comes from), so, like `manifest.rs`'s catalogs, it would only be
//! used when its minisign signature verifies; while
//! [`crate::manifest::TRUSTED_KEYS`] is empty nothing is fetched.
//!
//! docs/engine-protocol.md describes the format ("The cards file").

use crate::error::{Code, EngineError};
use crate::fatpack;
use crate::i18n::tr;
use anyhow::{Context, Result};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet};
use std::path::Path;

/// `kind` of a cards file.
pub const KIND: &str = "thimsy-linux-cards";
/// The format this installer reads.
pub const FORMAT: u64 = 1;
/// Where the bundled copy is in the catalog's files.
pub const BUNDLED: &str = "linux/cards.json";
pub const MIB: u64 = 1 << 20;
/// The card's info entry (OA-2): the one entry Android's vold mounts.
pub const INFO: &str = "info";
/// The parts a card is made of, in the order they are written.
pub const PART_NAMES: [&str; 5] = ["idbloader", "uboot", "boot", "root", "data"];
/// Key ids the installer knows (DEVICE-CATALOG 4.1).
pub const KEYS: [&str; 14] = [
    "power",
    "volume_up",
    "volume_down",
    "function",
    "home",
    "select",
    "start",
    "menu",
    "a",
    "b",
    "x",
    "y",
    "l1",
    "r1",
];
/// Variant question ids the installer knows (DEVICE-CATALOG 4.1).
pub const QUESTIONS: [&str; 2] = ["ddr", "panel"];

/// A file of the release, pinned by size and sha256.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Remote {
    pub file: String,
    pub bytes: u64,
    pub sha256: String,
    #[serde(default)]
    pub urls: Vec<String>,
}

/// One part of a card (D13): a zstd-compressed raw image and its bmap.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Part {
    /// `idbloader`, `uboot`, `boot`, `root` or `data`.
    pub name: String,
    /// The compressed file.
    pub file: String,
    pub bytes: u64,
    pub sha256: String,
    /// The decompressed image.
    pub image_bytes: u64,
    pub image_sha256: String,
    #[serde(default)]
    pub urls: Vec<String>,
    pub bmap: Remote,
}

/// A raw region outside the partition table (the idbloader).
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Region {
    pub name: String,
    pub offset: u64,
    pub bytes: u64,
    /// The part that fills it.
    pub part: String,
}

/// A partition table entry.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Entry {
    pub name: String,
    pub type_guid: String,
    pub offset: u64,
    pub bytes: u64,
    /// The part that fills it; none for `info`, which the engine makes.
    #[serde(default)]
    pub part: Option<String>,
}

/// The info partition's volume (DEVICE-CATALOG 6.1).
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct InfoSpec {
    pub label: String,
    /// `README.TXT`, with `@MODEL@`, `@VERSION@` and `@DEVICE@` to fill in.
    pub readme: String,
}

/// A family's card layout (DEVICE-CATALOG 4.5 step 4).
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Layout {
    /// Where the image ends (its backup GPT is its last sectors).
    pub image_bytes: u64,
    /// Where D60firstboot makes or finds the games drive.
    pub games_start: u64,
    #[serde(default)]
    pub regions: Vec<Region>,
    /// In table order.
    pub entries: Vec<Entry>,
    pub info: InfoSpec,
}

impl Layout {
    pub fn info_entry(&self) -> Option<(usize, &Entry)> {
        self.entries.iter().enumerate().find(|(_, e)| e.name == INFO)
    }
    /// (name, offset, bytes, part name) of every place a part goes, in
    /// offset order.
    pub fn slots(&self) -> Vec<(&str, u64, u64, &str)> {
        let mut v: Vec<(&str, u64, u64, &str)> = self
            .regions
            .iter()
            .map(|r| (r.name.as_str(), r.offset, r.bytes, r.part.as_str()))
            .chain(self.entries.iter().filter_map(|e| {
                e.part
                    .as_deref()
                    .map(|p| (e.name.as_str(), e.offset, e.bytes, p))
            }))
            .collect();
        v.sort_by_key(|s| s.1);
        v
    }
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum Status {
    Imported,
    Catalogued,
    Deferred,
}

#[derive(Debug, Clone, Copy, Default, Serialize, Deserialize, PartialEq, Eq, PartialOrd, Ord)]
#[serde(rename_all = "lowercase")]
pub enum Level {
    #[default]
    None,
    Built,
    Boots,
    Works,
    Certified,
}

/// The GUIDs the release pinned for this device's image (OA-9): used only
/// by `card-assemble --pinned-guids`, never on a user's card.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Pinned {
    pub disk: String,
    /// Entry name to GUID.
    pub entries: BTreeMap<String, String>,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Card {
    pub layout: String,
    pub min_bytes: u64,
    pub recommended_bytes: u64,
    /// Part name to the sha256 of the part (its compressed file).
    pub parts: BTreeMap<String, String>,
    pub pinned_guids: Pinned,
    /// The info volume's serial (name-based, as the release made it).
    pub info_serial: u32,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "kebab-case")]
pub enum Internal {
    Android,
    StockLinux,
    None,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum StartKind {
    None,
    Hold,
    Menu,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Start {
    pub kind: StartKind,
    #[serde(default)]
    pub keys: Vec<String>,
    #[serde(default)]
    pub item: Option<String>,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum BackKind {
    RemoveCard,
    Hold,
    None,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Back {
    pub kind: BackKind,
    #[serde(default)]
    pub keys: Vec<String>,
}

/// What the installer turns into the Done step's instructions.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Boot {
    pub slots: u32,
    pub slot: u32,
    #[serde(default)]
    pub slot_label: Option<String>,
    pub internal: Internal,
    pub start: Start,
    pub back_to_internal: Back,
    pub first_boot_minutes: u32,
    /// The board check's identity (DEVICE-CATALOG 7); none: not installable.
    #[serde(default)]
    pub board_id: Option<serde_json::Value>,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum Load {
    File,
    Builtin,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum Scope {
    Device,
    Pack,
}

/// Where a firmware file comes from (DEVICE-CATALOG 4.2).
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct FwSource {
    /// `linux-firmware`, `rocknix`, `rocknix-extra-firmware`, `upstream` or
    /// `thimsy-release`.
    pub kind: String,
    #[serde(default)]
    pub tag: Option<String>,
    #[serde(default)]
    pub commit: Option<String>,
    #[serde(default)]
    pub repo: Option<String>,
    #[serde(default)]
    pub path: Option<String>,
    #[serde(default)]
    pub replaces: Option<String>,
    #[serde(default)]
    pub made_from: Option<String>,
    /// `thimsy-release`: the member of the release's fixes tar (a plain
    /// name; by default the file's sha256).
    #[serde(default)]
    pub member: Option<String>,
}

impl FwSource {
    /// How the Downloads step names it: "linux-firmware 20260309",
    /// "ROCKNIX 20261101".
    pub fn display(&self) -> String {
        let name = match self.kind.as_str() {
            "rocknix" | "rocknix-extra-firmware" => "ROCKNIX",
            "thimsy-release" => "Thimsy",
            k => k,
        };
        let at = self
            .tag
            .clone()
            .or_else(|| self.commit.as_ref().map(|c| c.chars().take(12).collect()));
        match at {
            Some(at) => format!("{name} {at}"),
            None => name.to_string(),
        }
    }
}

/// A firmware file the card holds (DEVICE-CATALOG 4.2, locked).
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Firmware {
    pub path: String,
    pub purpose: String,
    #[serde(default)]
    pub driver: Option<String>,
    pub load: Load,
    pub scope: Scope,
    #[serde(default)]
    pub declared_by: Vec<String>,
    pub source: FwSource,
    #[serde(default)]
    pub licence: Option<String>,
    #[serde(default)]
    pub licence_note: Option<String>,
    #[serde(default)]
    pub licence_files: Vec<String>,
    #[serde(default)]
    pub origin: Vec<String>,
    /// A link in linux-firmware: written as a copy of this path's file.
    #[serde(default)]
    pub link_to: Option<String>,
    pub bytes: u64,
    pub sha256: String,
    #[serde(default)]
    pub urls: Vec<String>,
}

/// An optional firmware pack (DEVICE-CATALOG 4.3).
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Pack {
    pub id: String,
    pub name: String,
    #[serde(default)]
    pub default: bool,
    pub firmware: Vec<Firmware>,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Answer {
    pub value: String,
    pub text: String,
    pub how_to_tell: String,
    #[serde(default)]
    pub picture: Option<Remote>,
}

/// A variant question of a family (DEVICE-CATALOG 4.1).
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Question {
    pub id: String,
    pub answers: Vec<Answer>,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Device {
    pub id: String,
    pub family: String,
    #[serde(default)]
    pub image: Option<String>,
    #[serde(default)]
    pub dtb: Option<String>,
    #[serde(default)]
    pub model: Option<String>,
    pub name: String,
    pub maker: String,
    #[serde(default)]
    pub soc: Option<String>,
    pub status: Status,
    #[serde(default)]
    pub reason: Option<String>,
    #[serde(default)]
    pub level: Level,
    #[serde(default)]
    pub wave: Option<u32>,
    #[serde(default)]
    pub variant_of: Option<String>,
    #[serde(default)]
    pub variant: BTreeMap<String, String>,
    #[serde(default)]
    pub card: Option<Card>,
    #[serde(default)]
    pub boot: Option<Boot>,
    #[serde(default)]
    pub firmware: Vec<Firmware>,
    #[serde(default)]
    pub packs: Vec<Pack>,
    #[serde(default)]
    pub builtin_firmware: Vec<serde_json::Value>,
    #[serde(default)]
    pub notes: BTreeMap<String, String>,
}

impl Device {
    /// Imported, reported on at least once at build level, with a card, boot
    /// facts and a board identity: the installer offers it.
    pub fn installable(&self) -> bool {
        self.status == Status::Imported
            && self.level != Level::None
            && self.card.is_some()
            && self
                .boot
                .as_ref()
                .is_some_and(|b| b.board_id.as_ref().is_some_and(|v| !v.is_null()))
    }

    /// Why it isn't installable (translated), or None.
    pub fn reason_text(&self) -> Option<String> {
        if self.installable() {
            return None;
        }
        Some(match (self.status, &self.reason) {
            (Status::Deferred, Some(r)) => {
                tr("Not offered: {reason}").replace("{reason}", &tr(r))
            }
            _ => tr("Not ready yet"),
        })
    }

    /// The product it is a variant of, or itself.
    pub fn product(&self) -> &str {
        self.variant_of.as_deref().unwrap_or(&self.id)
    }

    pub fn soc_name(&self) -> String {
        self.soc
            .clone()
            .unwrap_or_else(|| self.family.to_uppercase())
    }

    /// Optional packs on by default.
    pub fn default_packs(&self) -> Vec<&str> {
        self.packs
            .iter()
            .filter(|p| p.default)
            .map(|p| p.id.as_str())
            .collect()
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Cards {
    pub kind: String,
    pub format: u64,
    pub release: String,
    /// Raised on every lock of the same release.
    pub manifest_version: u64,
    #[serde(default)]
    pub min_installer: Option<String>,
    /// The release's `SOURCE_DATE_EPOCH`: the info volume's time stamps.
    pub source_date_epoch: u64,
    /// What the release was locked from (ROCKNIX tag and commit,
    /// linux-firmware tag), recorded.
    #[serde(default)]
    pub sources: BTreeMap<String, String>,
    /// The release's firmware-fixes tar (`thimsy-release` files).
    #[serde(default)]
    pub fixes: Option<Remote>,
    pub layouts: BTreeMap<String, Layout>,
    #[serde(default)]
    pub parts: Vec<Part>,
    /// Variant questions, by family.
    #[serde(default)]
    pub questions: BTreeMap<String, Vec<Question>>,
    pub devices: Vec<Device>,
}

/// A loaded cards file and where it came from: `bundled` or `file`.
#[derive(Debug, Clone)]
pub struct Loaded {
    pub cards: Cards,
    pub source: &'static str,
}

fn bad(what: impl Into<String>) -> anyhow::Error {
    EngineError::new(
        Code::BadPackage,
        format!("the Thimsy Linux cards file can't be used: {}", what.into()),
    )
    .hint("This Thimsy Linux release can't be used. Report it, then try again with the next release.")
    .into()
}

macro_rules! ensure_cards {
    ($cond:expr, $($arg:tt)*) => {
        if !$cond {
            return Err(bad(format!($($arg)*)));
        }
    };
}

/// The cards file to use: `file` when given, else the bundled copy (None
/// when this installer has none).
pub fn load(files: &[(String, String)], file: Option<&Path>) -> Result<Option<Loaded>> {
    load_with(files, file, false)
}

/// [`load`], where a `file` may also use `file://` addresses when `local`
/// (`card-assemble`, which never writes a drive).
pub fn load_with(
    files: &[(String, String)],
    file: Option<&Path>,
    local: bool,
) -> Result<Option<Loaded>> {
    if let Some(f) = file {
        let raw = std::fs::read(f).with_context(|| format!("reading {}", f.display()))?;
        return Ok(Some(Loaded {
            cards: parse_with(&raw, local)?,
            source: "file",
        }));
    }
    match files.iter().find(|(n, _)| n == BUNDLED) {
        Some((_, text)) => Ok(Some(Loaded {
            cards: parse(text.as_bytes())?,
            source: "bundled",
        })),
        None => Ok(None),
    }
}

/// Why a newer cards file isn't looked for (logged by the commands that
/// write cards).
pub const NO_FETCH: &str =
    "using the cards file bundled with this installer: it has no release key to check a newer one with";

/// Parses and checks a cards file: its kind, format and `min_installer`
/// first (a newer format may have fields this installer doesn't know), then
/// the format-1 schema and every check of [`Cards::check`].
pub fn parse(raw: &[u8]) -> Result<Cards> {
    parse_with(raw, false)
}

/// [`parse`], taking `file://` addresses too when `local`.
pub fn parse_with(raw: &[u8], local: bool) -> Result<Cards> {
    let v: serde_json::Value =
        serde_json::from_slice(raw).map_err(|e| bad(format!("it isn't valid JSON ({e})")))?;
    let obj = v.as_object().ok_or_else(|| bad("it isn't a JSON object"))?;
    if obj.get("kind").and_then(|k| k.as_str()) != Some(KIND) {
        return Err(bad(format!("its kind isn't {KIND}")));
    }
    let format = obj.get("format").and_then(|f| f.as_u64());
    if format != Some(FORMAT) {
        let newer = format.is_some_and(|f| f > FORMAT);
        let e = EngineError::new(
            Code::BadPackage,
            format!(
                "the Thimsy Linux cards file has format {}; this installer reads format {FORMAT}",
                obj.get("format").cloned().unwrap_or(serde_json::Value::Null)
            ),
        );
        let e = if newer {
            e.hint("This Thimsy Linux release needs a newer Thimsy Installer. Download the latest installer, then try again.")
        } else {
            e.hint("This Thimsy Linux release can't be used. Report it, then try again with the next release.")
        };
        return Err(e.into());
    }
    // A null min_installer is the same as none.
    if let Some(mi) = obj.get("min_installer").filter(|v| !v.is_null()) {
        let need = mi.as_str().and_then(crate::package::parse_version);
        let Some(need) = need else {
            return Err(bad(format!("its min_installer {mi} is malformed")));
        };
        let have = crate::package::parse_version(crate::INSTALLER_VERSION)
            .expect("INSTALLER_VERSION parses");
        if need > have {
            return Err(EngineError::new(
                Code::BadPackage,
                format!(
                    "the Thimsy Linux cards file needs Thimsy Installer {mi} or newer; this is {}",
                    crate::INSTALLER_VERSION
                ),
            )
            .hint("This Thimsy Linux release needs a newer Thimsy Installer. Download the latest installer, then try again.")
            .into());
        }
    }
    let cards: Cards = serde_json::from_value(v).map_err(|e| bad(e.to_string()))?;
    cards.check_with(local)?;
    Ok(cards)
}

pub fn sha256_ok(s: &str) -> bool {
    s.len() == 64 && s.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

/// A plain file name (a release asset).
fn plain_name(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 255
        && s != "."
        && s != ".."
        && !s.chars().any(|c| {
            (c as u32) < 0x20 || matches!(c, '/' | '\\' | ':' | '*' | '?' | '"' | '<' | '>' | '|')
        })
}

/// Whether `url` is one this installer downloads from: `https://`; also
/// `file://` when `local` (`card-assemble`, in every build: it never
/// touches a drive, and the release build runs it on parts not yet
/// published) and in test builds.
pub fn url_ok(url: &str, local: bool) -> bool {
    url.starts_with("https://")
        || ((local || cfg!(test) || cfg!(feature = "test-hooks")) && url.starts_with("file://"))
}

/// Why a firmware path can't be one, or None: relative, `/`-separated, no
/// `..`, no backslash, no character FAT refuses, no name over 255.
pub fn path_problem(path: &str) -> Option<&'static str> {
    if path.is_empty() || path.starts_with('/') {
        return Some("it isn't a relative path");
    }
    for p in path.split('/') {
        if p.is_empty() || p == "." || p == ".." {
            return Some("it has an empty, . or .. part");
        }
        let refused = |c: char| {
            (c as u32) < 0x20 || matches!(c, '"' | '*' | ':' | '<' | '>' | '?' | '\\' | '|')
        };
        if p.chars().any(refused) {
            return Some("it has a character FAT refuses");
        }
        if p.ends_with(' ') || p.ends_with('.') {
            return Some("a name ends with a space or a dot");
        }
        if p.encode_utf16().count() > 255 {
            return Some("a name is longer than 255 characters");
        }
    }
    None
}

impl Cards {
    pub fn device(&self, id: &str) -> Result<&Device> {
        self.devices.iter().find(|d| d.id == id).ok_or_else(|| {
            EngineError::new(
                Code::BadInput,
                format!("{id:?} isn't a device of Thimsy Linux {}", self.release),
            )
            .into()
        })
    }

    pub fn part(&self, sha256: &str) -> Option<&Part> {
        self.parts.iter().find(|p| p.sha256 == sha256)
    }

    pub fn layout_of(&self, d: &Device) -> Option<&Layout> {
        d.card.as_ref().and_then(|c| self.layouts.get(&c.layout))
    }

    /// A device's parts with the place each goes: (slot name, offset, slot
    /// bytes, part), in offset order.
    pub fn parts_of<'a>(
        &'a self,
        d: &'a Device,
    ) -> Result<Vec<(&'a str, u64, u64, &'a Part)>> {
        let card = d
            .card
            .as_ref()
            .ok_or_else(|| bad(format!("{} has no card", d.id)))?;
        let layout = self
            .layouts
            .get(&card.layout)
            .ok_or_else(|| bad(format!("{} names the unknown layout {}", d.id, card.layout)))?;
        let mut out = Vec::new();
        for (slot, offset, bytes, part) in layout.slots() {
            let sha = card
                .parts
                .get(part)
                .ok_or_else(|| bad(format!("{} has no {part} part", d.id)))?;
            let p = self
                .part(sha)
                .ok_or_else(|| bad(format!("{}'s {part} part {sha} isn't listed", d.id)))?;
            out.push((slot, offset, bytes, p));
        }
        Ok(out)
    }

    /// The packs a card gets: the defaults and the ones asked for. An
    /// unknown pack is `bad_input`.
    pub fn packs_of<'a>(&self, d: &'a Device, asked: &[String]) -> Result<Vec<&'a Pack>> {
        for a in asked {
            if !d.packs.iter().any(|p| &p.id == a) {
                return Err(EngineError::new(
                    Code::BadInput,
                    format!("{} has no firmware pack {a:?}", d.id),
                )
                .into());
            }
        }
        Ok(d.packs
            .iter()
            .filter(|p| p.default || asked.contains(&p.id))
            .collect())
    }

    /// The firmware files a card holds: the device's `file` entries of
    /// `device` scope and those of `packs`, sorted by path.
    pub fn card_files<'a>(&self, d: &'a Device, packs: &[&'a Pack]) -> Vec<&'a Firmware> {
        let mut v: Vec<&Firmware> = d
            .firmware
            .iter()
            .filter(|f| f.scope == Scope::Device)
            .chain(packs.iter().copied().flat_map(|p| p.firmware.iter()))
            .filter(|f| f.load == Load::File)
            .collect();
        v.sort_by(|a, b| a.path.cmp(&b.path));
        v.dedup_by(|a, b| a.path == b.path);
        v
    }

    /// `README.TXT` for a device's card: the layout's text with its
    /// placeholders filled in and CRLF line ends.
    pub fn readme(&self, d: &Device, layout: &Layout) -> Result<Vec<u8>> {
        let model = d.model.as_deref().unwrap_or(&d.name);
        let text = layout
            .info
            .readme
            .replace("@MODEL@", model)
            .replace("@VERSION@", &self.release)
            .replace("@DEVICE@", &d.id);
        if let Some(i) = text.find('@') {
            let rest = &text[i + 1..];
            if let Some(j) = rest.find('@') {
                let name = &rest[..j];
                let upper = name.bytes().all(|b| b.is_ascii_uppercase() || b == b'_');
                if !name.is_empty() && upper {
                    return Err(bad(format!("its README has an unknown placeholder @{name}@")));
                }
            }
        }
        let text = text.replace("\r\n", "\n").replace('\n', "\r\n");
        Ok(text.into_bytes())
    }

    /// `firmware.json` (DEVICE-CATALOG 6.1): sorted keys, no spaces.
    pub fn firmware_json(&self, d: &Device, packs: &[&Pack], files: &[&Firmware]) -> Vec<u8> {
        let list: Vec<serde_json::Value> = files
            .iter()
            .map(|f| {
                serde_json::json!({"path": f.path, "bytes": f.bytes, "sha256": f.sha256,
                    "source": f.source.display()})
            })
            .collect();
        let v = serde_json::json!({
            "format": 1,
            "device": d.id,
            "release": self.release,
            "manifest_version": self.manifest_version,
            "written_by": format!("thimsy-installer {}", crate::INSTALLER_VERSION),
            "packs": packs.iter().map(|p| p.id.as_str()).collect::<Vec<_>>(),
            "files": list,
        });
        serde_json::to_vec(&v).expect("JSON serializes")
    }

    /// The info volume's spec for a device.
    pub fn info_spec(&self, d: &Device, layout: &Layout) -> Result<fatpack::Spec> {
        let card = d
            .card
            .as_ref()
            .ok_or_else(|| bad(format!("{} has no card", d.id)))?;
        let (_, e) = layout
            .info_entry()
            .ok_or_else(|| bad(format!("layout {} has no info entry", card.layout)))?;
        Ok(fatpack::Spec {
            bytes: e.bytes,
            hidden_sectors: u32::try_from(e.offset / 512)
                .map_err(|_| bad("the info entry lies too far into the card"))?,
            label: layout.info.label.clone(),
            serial: card.info_serial,
            epoch: self.source_date_epoch,
        })
    }

    /// Checks the info volume would hold a card's files (with `files` for
    /// their sizes, `json` for `firmware.json`, or none of them).
    pub fn check_fits(
        &self,
        d: &Device,
        layout: &Layout,
        files: Option<(&[&Firmware], usize)>,
    ) -> Result<()> {
        let spec = self.info_spec(d, layout)?;
        let readme = self.readme(d, layout)?;
        let mut fs = vec![fatpack::File {
            path: "README.TXT".into(),
            len: readme.len() as u64,
            data: &[],
            attr: 0,
        }];
        if let Some((list, json)) = files {
            for f in list {
                fs.push(fatpack::File {
                    path: format!("firmware/{}", f.path),
                    len: f.bytes,
                    data: &[],
                    attr: 0,
                });
            }
            fs.push(fatpack::File {
                path: "firmware.json".into(),
                len: json as u64,
                data: &[],
                attr: fatpack::ATTR_HIDDEN | fatpack::ATTR_SYSTEM,
            });
        }
        let dirs = [fatpack::Dir {
            path: "firmware".into(),
            attr: fatpack::ATTR_HIDDEN | fatpack::ATTR_SYSTEM,
        }];
        fatpack::plan(&spec, &fs, &dirs).map(|_| ())
    }

    /// Whether the info volume holds the device's own firmware with
    /// `packs` (and `firmware.json`), as [`Cards::check_fits`] counts it.
    pub fn packs_fit(&self, d: &Device, packs: &[&Pack]) -> bool {
        let Some(layout) = self.layout_of(d) else {
            return false;
        };
        let files = self.card_files(d, packs);
        let json = self.firmware_json(d, packs, &files);
        self.check_fits(d, layout, Some((files.as_slice(), json.len())))
            .is_ok()
    }

    /// Refuses packs that don't fit the info volume with the device's own
    /// firmware and its default packs (`bad_input`), before anything is
    /// downloaded. A pack goes on the card whole or not at all; nothing is
    /// left out to make room (DEVICE-CATALOG 4.3, OA-62). The default card
    /// fitting is checked when the cards file is loaded.
    pub fn check_packs_fit(&self, d: &Device, chosen: &[&Pack]) -> Result<()> {
        if self.packs_fit(d, chosen) {
            return Ok(());
        }
        let defaults: Vec<&Pack> = chosen.iter().copied().filter(|p| p.default).collect();
        let asked: Vec<&Pack> = chosen.iter().copied().filter(|p| !p.default).collect();
        if asked.is_empty() {
            let layout = self
                .layout_of(d)
                .ok_or_else(|| bad(format!("{} has no layout", d.id)))?;
            let files = self.card_files(d, chosen);
            let json = self.firmware_json(d, chosen, &files);
            return self
                .check_fits(d, layout, Some((files.as_slice(), json.len())))
                .with_context(|| format!("{}'s firmware", d.id));
        }
        // Name the pack that doesn't fit by itself, else all that were
        // asked for: together they don't.
        let alone = asked.iter().copied().find(|p| {
            let mut v = defaults.clone();
            v.push(*p);
            !self.packs_fit(d, &v)
        });
        let ids = match alone {
            Some(p) => p.id.clone(),
            None => asked.iter().map(|p| p.id.as_str()).collect::<Vec<_>>().join(", "),
        };
        Err(EngineError::new(
            Code::BadInput,
            format!(
                "the firmware pack {ids} doesn't fit in the info partition of the {} card with the device's own firmware",
                d.name
            ),
        )
        .hint("This extra doesn't fit on this device's card. Turn it off, then try again.")
        .into())
    }

    /// Every check of the format (linux-cfw-flow 4): names, hashes, URLs,
    /// paths, layouts, parts, and each installable device in full.
    pub fn check(&self) -> Result<()> {
        self.check_with(false)
    }

    /// [`Cards::check`], taking `file://` addresses too when `local`.
    pub fn check_with(&self, local: bool) -> Result<()> {
        ensure_cards!(!self.release.is_empty(), "it has no release");
        let remote = |r: &Remote, what: &str| -> Result<()> {
            ensure_cards!(
                plain_name(&r.file),
                "{what}: {:?} isn't a plain file name",
                r.file
            );
            ensure_cards!(sha256_ok(&r.sha256), "{what}: malformed sha256");
            for u in &r.urls {
                ensure_cards!(url_ok(u, local), "{what}: {u} isn't an https:// address");
            }
            Ok(())
        };
        if let Some(f) = &self.fixes {
            remote(f, "the fixes tar")?;
        }
        let mut seen_parts = BTreeSet::new();
        for p in &self.parts {
            ensure_cards!(
                PART_NAMES.contains(&p.name.as_str()),
                "part {} has the unknown name {}",
                p.file,
                p.name
            );
            ensure_cards!(
                seen_parts.insert(&p.sha256),
                "part {} is listed twice",
                p.sha256
            );
            remote(
                &Remote {
                    file: p.file.clone(),
                    bytes: p.bytes,
                    sha256: p.sha256.clone(),
                    urls: p.urls.clone(),
                },
                &format!("part {}", p.file),
            )?;
            ensure_cards!(
                sha256_ok(&p.image_sha256),
                "part {}: malformed sha256",
                p.file
            );
            remote(&p.bmap, &format!("the bmap of part {}", p.file))?;
        }
        for (name, l) in &self.layouts {
            check_layout(name, l)?;
        }
        for (family, qs) in &self.questions {
            for q in qs {
                ensure_cards!(
                    QUESTIONS.contains(&q.id.as_str()),
                    "{family}: unknown question {}",
                    q.id
                );
                ensure_cards!(
                    q.answers.len() >= 2,
                    "{family}: question {} has one answer",
                    q.id
                );
                for a in &q.answers {
                    if let Some(p) = &a.picture {
                        remote(p, &format!("{family}: a picture of question {}", q.id))?;
                    }
                }
            }
        }
        let mut ids = BTreeSet::new();
        for d in &self.devices {
            ensure_cards!(ids.insert(d.id.as_str()), "device {} is listed twice", d.id);
            ensure_cards!(
                d.status != Status::Deferred || d.reason.is_some(),
                "{} is deferred without a reason",
                d.id
            );
            for f in d
                .firmware
                .iter()
                .chain(d.packs.iter().flat_map(|p| p.firmware.iter()))
            {
                if let Some(why) = path_problem(&f.path) {
                    return Err(bad(format!("{}: firmware {:?}: {why}", d.id, f.path)));
                }
                ensure_cards!(
                    sha256_ok(&f.sha256),
                    "{}: firmware {}: malformed sha256",
                    d.id,
                    f.path
                );
                for u in &f.urls {
                    ensure_cards!(
                        url_ok(u, local),
                        "{}: firmware {}: {u} isn't an https:// address",
                        d.id,
                        f.path
                    );
                }
                if f.source.kind == "thimsy-release" {
                    ensure_cards!(
                        self.fixes.is_some(),
                        "{}: firmware {} comes from the fixes tar, which isn't listed",
                        d.id,
                        f.path
                    );
                    if let Some(m) = &f.source.member {
                        ensure_cards!(
                            plain_name(m),
                            "{}: firmware {}: bad member name",
                            d.id,
                            f.path
                        );
                    }
                }
            }
            if d.installable() {
                self.check_installable(d)?;
            }
        }
        self.check_variants()
    }

    fn check_installable(&self, d: &Device) -> Result<()> {
        let card = d.card.as_ref().expect("installable devices have a card");
        let layout = self
            .layouts
            .get(&card.layout)
            .ok_or_else(|| bad(format!("{} names the unknown layout {}", d.id, card.layout)))?;
        ensure_cards!(
            card.min_bytes > layout.games_start,
            "{}: min_bytes {} leaves no room for games",
            d.id,
            card.min_bytes
        );
        for (slot, _, bytes, part) in self.parts_of(d)? {
            ensure_cards!(
                part.image_bytes.div_ceil(4096) * 4096 <= bytes,
                "{}: the {} part ({} bytes) doesn't fit {slot} ({bytes} bytes)",
                d.id,
                part.name,
                part.image_bytes
            );
        }
        let boot = d.boot.as_ref().expect("installable devices have boot facts");
        ensure_cards!(
            (1..=boot.slots).contains(&boot.slot),
            "{}: bad card slot",
            d.id
        );
        let keys = boot.start.keys.iter().chain(&boot.back_to_internal.keys);
        for k in keys {
            ensure_cards!(KEYS.contains(&k.as_str()), "{}: unknown key {k}", d.id);
        }
        ensure_cards!(
            boot.start.kind == StartKind::None || !boot.start.keys.is_empty(),
            "{}: starting the card needs keys, and none are named",
            d.id
        );
        ensure_cards!(
            boot.back_to_internal.kind != BackKind::Hold || !boot.back_to_internal.keys.is_empty(),
            "{}: starting the internal system needs keys, and none are named",
            d.id
        );
        let pinned = &card.pinned_guids;
        for g in std::iter::once(&pinned.disk).chain(pinned.entries.values()) {
            ensure_cards!(
                crate::gpt::Guid::parse(g).is_ok(),
                "{}: pinned GUID {g:?} is malformed",
                d.id
            );
        }
        // Paths of one card that differ only by case, one path listed with
        // two different files (the card would keep only one), or a file
        // where a folder is: FAT can't hold them. Only files the card holds
        // count, the device's and the packs' alike.
        let all: Vec<&Firmware> = d
            .firmware
            .iter()
            .chain(d.packs.iter().flat_map(|p| p.firmware.iter()))
            .filter(|f| f.load == Load::File)
            .collect();
        let mut seen: BTreeMap<String, &Firmware> = BTreeMap::new();
        for f in &all {
            let key = f.path.to_uppercase();
            if let Some(other) = seen.get(&key) {
                ensure_cards!(
                    other.path == f.path,
                    "{}: {} and {} differ only by case",
                    d.id,
                    f.path,
                    other.path
                );
                ensure_cards!(
                    other.sha256 == f.sha256 && other.bytes == f.bytes,
                    "{}: {} is listed twice, as two different files",
                    d.id,
                    f.path
                );
            }
            seen.insert(key, *f);
        }
        for f in &all {
            let mut up = String::new();
            for p in f.path.split('/') {
                if !up.is_empty() {
                    ensure_cards!(
                        !seen.contains_key(&up.to_uppercase()),
                        "{}: {} is both a file and a folder",
                        d.id,
                        up
                    );
                    up.push('/');
                }
                up.push_str(p);
            }
            if let Some(target) = &f.link_to {
                let t = all.iter().find(|g| &g.path == target);
                ensure_cards!(
                    t.is_some_and(|t| t.sha256 == f.sha256 && t.bytes == f.bytes),
                    "{}: {} links to {target}, which isn't the same file on this card",
                    d.id,
                    f.path
                );
            } else if f.source.kind != "thimsy-release" {
                ensure_cards!(
                    !f.urls.is_empty(),
                    "{}: firmware {} has no address",
                    d.id,
                    f.path
                );
            }
        }
        // The default card, firmware and all, fits the info partition.
        let packs = self.packs_of(d, &[])?;
        let files = self.card_files(d, &packs);
        let json = self.firmware_json(d, &packs, &files);
        self.check_fits(d, layout, Some((files.as_slice(), json.len())))
            .with_context(|| format!("{}'s firmware", d.id))
    }

    /// Variant answers pick exactly one device of a product.
    fn check_variants(&self) -> Result<()> {
        let mut products: BTreeMap<&str, Vec<&Device>> = BTreeMap::new();
        for d in &self.devices {
            if d.variant_of.is_some() {
                products.entry(d.product()).or_default().push(d);
            }
        }
        for (product, devs) in products {
            let family = &devs[0].family;
            let keys: BTreeSet<&String> = devs[0].variant.keys().collect();
            ensure_cards!(!keys.is_empty(), "{product}: a variant with no answers");
            let qs = self.questions.get(family).map(Vec::as_slice).unwrap_or(&[]);
            let mut seen = BTreeSet::new();
            for d in &devs {
                ensure_cards!(
                    &d.family == family,
                    "{product}: variants of different families"
                );
                let k: BTreeSet<&String> = d.variant.keys().collect();
                ensure_cards!(
                    k == keys,
                    "{product}: its variants answer different questions"
                );
                for (q, a) in &d.variant {
                    let known = qs
                        .iter()
                        .find(|x| &x.id == q)
                        .is_some_and(|x| x.answers.iter().any(|y| &y.value == a));
                    ensure_cards!(
                        known,
                        "{product}: {} answers {q} with {a}, which isn't an answer",
                        d.id
                    );
                }
                ensure_cards!(
                    seen.insert(&d.variant),
                    "{product}: two variants have the same answers"
                );
            }
        }
        Ok(())
    }
}

fn check_layout(name: &str, l: &Layout) -> Result<()> {
    let gpt_end = crate::gpt::primary_end(512);
    ensure_cards!(
        l.image_bytes % MIB == 0,
        "layout {name}: the image size isn't whole MiB"
    );
    let mut end = 0u64;
    for r in &l.regions {
        ensure_cards!(
            PART_NAMES.contains(&r.part.as_str()),
            "layout {name}: region {} has the unknown part {}",
            r.name,
            r.part
        );
        ensure_cards!(
            r.offset >= gpt_end.max(end) && r.offset % 4096 == 0 && r.bytes % 4096 == 0,
            "layout {name}: region {} is out of order or not aligned",
            r.name
        );
        end = r.offset + r.bytes;
    }
    ensure_cards!(
        !l.entries.is_empty() && l.entries.len() <= crate::gpt::ENTRIES as usize,
        "layout {name}: bad entry count"
    );
    let mut parts_seen = BTreeSet::new();
    for r in &l.regions {
        ensure_cards!(
            parts_seen.insert(r.part.as_str()),
            "layout {name}: part {} twice",
            r.part
        );
    }
    let mut names = BTreeSet::new();
    for e in &l.entries {
        ensure_cards!(
            !e.name.is_empty() && names.insert(e.name.as_str()),
            "layout {name}: an entry name is empty or repeated"
        );
        ensure_cards!(
            crate::gpt::Guid::parse(&e.type_guid).is_ok(),
            "layout {name}: entry {} has a malformed type",
            e.name
        );
        ensure_cards!(
            e.offset >= end && e.offset % MIB == 0 && e.bytes % MIB == 0 && e.bytes > 0,
            "layout {name}: entry {} is out of order or not aligned to 1 MiB",
            e.name
        );
        end = e.offset + e.bytes;
        if let Some(p) = &e.part {
            ensure_cards!(
                PART_NAMES.contains(&p.as_str()) && parts_seen.insert(p.as_str()),
                "layout {name}: entry {} has an unknown or repeated part {p}",
                e.name
            );
        }
    }
    let Some((index, info)) = l.info_entry() else {
        return Err(bad(format!("layout {name} has no info entry")));
    };
    ensure_cards!(
        info.part.is_none(),
        "layout {name}: the info entry can't have a part"
    );
    let behind = l
        .entries
        .iter()
        .find(|e| e.name == "data")
        .is_some_and(|d| d.offset + d.bytes == info.offset);
    ensure_cards!(behind, "layout {name}: info doesn't follow data");
    ensure_cards!(
        index + 1 == l.entries.len(),
        "layout {name}: info isn't the last entry"
    );
    ensure_cards!(
        l.image_bytes == info.offset + info.bytes + MIB,
        "layout {name}: the image doesn't end 1 MiB after info"
    );
    ensure_cards!(
        l.games_start == info.offset + info.bytes + 2 * MIB,
        "layout {name}: games doesn't start 2 MiB after info"
    );
    // Exactly one entry vold mounts, info, at entry 7 or lower.
    let table = crate::gpt::Table {
        disk_guid: crate::gpt::Guid::NIL,
        entries: l
            .entries
            .iter()
            .map(|e| crate::gpt::Entry {
                name: e.name.clone(),
                type_guid: crate::gpt::Guid::parse(&e.type_guid).expect("checked above"),
                guid: crate::gpt::Guid::NIL,
                first_lba: e.offset / 512,
                last_lba: (e.offset + e.bytes) / 512 - 1,
            })
            .collect(),
    };
    crate::gpt::check_vold(&table, INFO).map_err(|e| bad(format!("layout {name}: {e}")))?;
    fatpack::geometry(info.bytes).map_err(|e| bad(format!("layout {name}: {e}")))?;
    ensure_cards!(
        !l.info.label.is_empty(),
        "layout {name}: the info volume has no label"
    );
    Ok(())
}
