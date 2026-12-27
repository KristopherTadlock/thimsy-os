//! The device and profile catalog: what can be installed, from which official
//! firmware, where its Thimsy packages are published and how it's flashed.
//! Data only; no code. Builds (the steps, their files and the result's hash)
//! come from the packages themselves.

use crate::host::Host;
use anyhow::{bail, Context, Result};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::path::Path;

include!(concat!(env!("OUT_DIR"), "/bundled_catalog.rs"));

/// The values the text fields the engine and app match on may have.
const STATUSES: &[&str] = &["candidate", "testing", "supported"];
const SOURCE_KINDS: &[&str] = &["archive7z", "file"];
const CONTAINER_FORMATS: &[&str] = &["pac"];
const FLASH_METHODS: &[&str] = &["spd", "fastboot", "qdl", "spflash"];
const UNLOCK_ROUTES: &[&str] = &["automated", "guided", "none"];
/// Those `detect` knows by itself; the driver setup looks for "download".
const USB_MODES: &[&str] = &["download", "fastboot", "edl", "brom", "preloader"];

/// A file of the official firmware's download, pinned by size and sha256.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Artifact {
    pub id: String,
    /// File name in the cache and on release pages.
    pub file: String,
    pub size: u64,
    pub sha256: String,
    #[serde(default)]
    pub urls: Vec<String>,
    /// Shown when the file can't be downloaded automatically.
    #[serde(default)]
    pub note: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct CatalogRoot {
    pub version: String,
    pub release: String,
}

/// Where to download a device's Thimsy package for a profile. Nothing here
/// pins a build: any package whose own `pack.json` checks out is accepted
/// (see `package`).
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Package {
    /// File name in the cache and in import folders.
    pub file: String,
    /// Where the latest package is published. Empty: the user downloads it
    /// and chooses it (`note` says where).
    #[serde(default)]
    pub urls: Vec<String>,
    /// Published in pieces (release assets are limited to 2 GiB): the
    /// package is these, end to end.
    #[serde(default)]
    pub parts: Vec<PackagePart>,
    /// About how large the package is, for the free-space check before it's
    /// downloaded. A download over about twice this is refused, so it has to
    /// follow a package that grows.
    pub approx_size: u64,
    /// Shown when the package can't be downloaded automatically.
    #[serde(default)]
    pub note: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct PackagePart {
    pub file: String,
    pub urls: Vec<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
#[serde(deny_unknown_fields)]
pub struct Requires {
    #[serde(default)]
    pub android_api: Option<u32>,
    #[serde(default)]
    pub armv82: Option<bool>,
    #[serde(default)]
    pub vulkan: Option<bool>,
    #[serde(default)]
    pub min_ram_gb: Option<u32>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ProfileItem {
    pub id: String,
    pub name: String,
    #[serde(default)]
    pub systems: Option<String>,
    #[serde(default)]
    pub requires: Requires,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Core {
    pub id: String,
    pub system: String,
    #[serde(default)]
    pub default: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Profile {
    pub id: String,
    pub name: String,
    pub summary: String,
    #[serde(default)]
    pub order: u32,
    #[serde(default)]
    pub emulators: Vec<ProfileItem>,
    #[serde(default)]
    pub apps: Vec<ProfileItem>,
    #[serde(default)]
    pub cores: Vec<Core>,
    /// Effective-setting key → value (Nano and emulator defaults).
    #[serde(default)]
    pub settings: BTreeMap<String, String>,
    /// Setting keys the user may override (`*` suffix = prefix match).
    #[serde(default)]
    pub editable: Vec<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum InstallSupport {
    Automated,
    Guided,
    Untested,
    None,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Support {
    pub build: String,
    pub boot: String,
    pub install: BTreeMap<Host, InstallSupport>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct UsbId {
    pub vid: u16,
    pub pid: u16,
    pub mode: String,
    pub label: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
#[serde(deny_unknown_fields)]
pub struct Identify {
    #[serde(default)]
    pub usb: Vec<UsbId>,
    #[serde(default)]
    pub adb_model: Option<String>,
    #[serde(default)]
    pub fastboot_product: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Source {
    pub id: String,
    pub name: String,
    /// "archive7z" (volumes extracted with `password`) or "file".
    pub kind: String,
    #[serde(default)]
    pub password: Option<String>,
    pub parts: Vec<Artifact>,
    /// File inside the archive.
    pub contains: String,
    pub container: Container,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Container {
    pub format: String, // "pac"
    pub size: u64,
    pub sha256: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Flash {
    /// "spd" (bundled spd_dump), "fastboot", "qdl", "spflash".
    pub method: String,
    /// PAC entries holding FDL1 and FDL2 (spd).
    #[serde(default)]
    pub fdl: Vec<String>,
    /// Entries written in update mode (keeps data).
    #[serde(default)]
    pub update: Vec<String>,
    /// PAC entries update mode doesn't write but relies on: the device must
    /// already hold exactly these images (a matching base), checked before
    /// the first write. Required when `update` is set; never names an entry
    /// `update` writes.
    #[serde(default)]
    pub update_check: Vec<String>,
    /// PAC entries that are read back and compared once everything is
    /// written, when the mode writes them; one that differs is written
    /// again, once. Only partitions the loader stores exactly as sent.
    #[serde(default)]
    pub read_back: Vec<String>,
    /// Device partitions a full install writes and an update writes, as the
    /// plan shows them before anything is built. Flashing refuses to start
    /// when the firmware would write anything else.
    #[serde(default)]
    pub writes_full: Vec<String>,
    #[serde(default)]
    pub writes_update: Vec<String>,
    /// Device partitions erased in full mode (fresh install).
    #[serde(default)]
    pub erase_full: Vec<String>,
    /// Extra entries never written, on top of `backup="1"` ones.
    #[serde(default)]
    pub never_write: Vec<String>,
    /// Device partitions that are written although they aren't in the PAC's
    /// `<Partitions>` table, so they can't be checked against the device's
    /// table before the first write: the boot-area loaders (`splloader`).
    /// Writing or erasing any other partition missing from the table is
    /// refused. Each name must be a PAC entry's partition outside the table.
    #[serde(default)]
    pub unchecked_partitions: Vec<String>,
    /// The device reports its partition sizes in 8 KiB units rather than
    /// KiB (UMS9620, as on the RG Cube), so `spd_dump partition_list_4k`
    /// reads its table. Either way the table is in MiB and checked against
    /// the PAC's before the first write.
    #[serde(default)]
    pub partition_list_4k: bool,
    /// Seconds the tool waits for the device.
    #[serde(default = "default_wait")]
    pub wait_seconds: u32,
}
fn default_wait() -> u32 {
    300
}

/// Thimsy Linux on this device: a boot-card disk image instead of an
/// Android package (universal_installer.md 7.3, A65). The image carries
/// GPT entries 1-5 (uboot, boot, root, data, info); the installer writes
/// it to a card and creates entry 6, the games drive, at full card size.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct LinuxInstall {
    /// Where the Linux disk image is published, when it is. Absent: the
    /// user chooses an image file they already have.
    #[serde(default)]
    pub image: Option<Package>,
    /// The published image's sha256 (of the assembled file, when it is
    /// published in parts). Required whenever `image` is set (the
    /// catalog is refused without it): a published image is never
    /// written with no integrity check. `sdcard-write` refuses any
    /// image that doesn't hash to it, before the card is touched -- a
    /// corrupt or wrong download is never written. Absent only when
    /// no image is published and the user chooses a file; then only a
    /// caller-supplied `--expect-sha256` is checked (the app's flow that
    /// obtains it lands in slice 5). Kept beside `image`, not in `Package`: an Android
    /// package pins nothing (its own manifest is the check), a disk
    /// image has no manifest.
    #[serde(default)]
    pub image_sha256: Option<String>,
    /// Smallest card the installer accepts, bytes.
    pub min_card_bytes: u64,
    /// The unit's own vendor BL31 is swapped into the card's u-boot
    /// (RK3566, decision 18). The swap itself is a later slice; the flag
    /// records that this device needs it.
    #[serde(default)]
    pub bl31_swap: bool,
    /// Linux profiles offered on this device (small/medium/large/ultra),
    /// for the install.json preseed. Required: no default offer.
    #[serde(default)]
    pub profiles: Vec<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Step {
    pub title: String,
    pub body: String,
    #[serde(default)]
    pub link: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Unlock {
    pub route: String, // automated | guided | none
    #[serde(default)]
    pub steps: Vec<Step>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Guides {
    #[serde(default)]
    pub backup: Vec<Step>,
    pub unlock: Unlock,
    #[serde(default)]
    pub download_mode: Vec<Step>,
    #[serde(default)]
    pub first_boot: Vec<Step>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Hardware {
    pub android_api: u32,
    pub armv82: bool,
    pub vulkan: bool,
    pub ram_gb: u32,
    pub gpu: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Device {
    pub id: String,
    pub name: String,
    pub maker: String,
    pub soc: String,
    pub display: String,
    pub status: String, // candidate | testing | supported
    pub hardware: Hardware,
    #[serde(default)]
    pub capabilities: Vec<String>,
    pub support: Support,
    /// Shown when this computer can't install the device.
    #[serde(default)]
    pub host_message: Option<String>,
    #[serde(default)]
    pub identify: Identify,
    #[serde(default)]
    pub notes: Vec<String>,
    #[serde(default)]
    pub blocks: Vec<String>,
    /// Device-specific setting overrides (beat the profile).
    #[serde(default)]
    pub settings: BTreeMap<String, String>,
    #[serde(default)]
    pub source: Option<Source>,
    /// Profile → where its Thimsy package is published. A profile listed
    /// here can be built for the device.
    #[serde(default)]
    pub packages: BTreeMap<String, Package>,
    #[serde(default)]
    pub flash: Option<Flash>,
    /// Thimsy Linux boot-card install, when the device has one.
    #[serde(default)]
    pub linux: Option<LinuxInstall>,
    /// What an already-unlocked device must be running for an update
    /// (keeps data) to be safe.
    #[serde(default)]
    pub update_requires: Option<String>,
    pub guides: Guides,
}

impl Device {
    /// Whether the installer can build firmware for the device at all.
    pub fn buildable(&self) -> bool {
        self.source.is_some() && !self.packages.is_empty()
    }

    pub fn install_on(&self, host: Host) -> InstallSupport {
        self.support
            .install
            .get(&host)
            .cloned()
            .unwrap_or(InstallSupport::None)
    }
}

/// One game system on a prepared card (catalog/systems.yaml, generated
/// from mods/nano-systems.txt by installer/tools/gen_systems.py).
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct SystemFolder {
    /// The `ROMs/<folder>` name.
    pub folder: String,
    /// Extensions Nano's list names for it, where it names any. Sorting a
    /// user's ROMs by extension only ever uses these; a shared extension
    /// is reported, never guessed (open decision 15).
    #[serde(default)]
    pub extensions: Vec<String>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
struct SystemsFile {
    systems: Vec<SystemFolder>,
}

#[derive(Debug, Clone)]
pub struct Catalog {
    pub root: CatalogRoot,
    pub profiles: Vec<Profile>,
    pub devices: Vec<Device>,
    pub systems: Vec<SystemFolder>,
    /// Raw files, for translation tables (`i18n/<code>.yaml`).
    pub files: Vec<(String, String)>,
}

impl Catalog {
    /// The catalog built into this engine.
    pub fn bundled() -> Result<Catalog> {
        Self::from_files(
            BUNDLED
                .iter()
                .map(|(n, t)| (n.to_string(), t.to_string()))
                .collect(),
        )
    }

    /// A catalog directory (same layout as installer/catalog).
    pub fn from_dir(dir: &Path) -> Result<Catalog> {
        let mut files = Vec::new();
        fn walk(d: &Path, root: &Path, out: &mut Vec<(String, String)>) -> Result<()> {
            for e in std::fs::read_dir(d)? {
                let p = e?.path();
                if p.is_dir() {
                    walk(&p, root, out)?;
                } else if p.extension().is_some_and(|x| x == "yaml") {
                    let rel = p.strip_prefix(root)?.to_string_lossy().replace('\\', "/");
                    out.push((rel, std::fs::read_to_string(&p)?));
                }
            }
            Ok(())
        }
        walk(dir, dir, &mut files)?;
        Self::from_files(files)
    }

    pub fn from_files(mut files: Vec<(String, String)>) -> Result<Catalog> {
        files.sort();
        let mut root = None;
        let mut profiles = Vec::new();
        let mut devices = Vec::new();
        let mut systems = Vec::new();
        for (name, text) in &files {
            if name == "catalog.yaml" {
                root = Some(
                    serde_yaml::from_str::<CatalogRoot>(text)
                        .with_context(|| format!("in {name}"))?,
                );
            } else if name.starts_with("profiles/") {
                profiles.push(
                    serde_yaml::from_str::<Profile>(text).with_context(|| format!("in {name}"))?,
                );
            } else if name == "systems.yaml" {
                systems = serde_yaml::from_str::<SystemsFile>(text)
                    .with_context(|| format!("in {name}"))?
                    .systems;
            } else if name.starts_with("devices/") {
                devices.push(
                    serde_yaml::from_str::<Device>(text).with_context(|| format!("in {name}"))?,
                );
            } else if !name.starts_with("i18n/") {
                // A misplaced device or profile must not silently be missing.
                bail!("{name} is not in a folder the catalog reads");
            }
        }
        let root = root.context("catalog.yaml is missing")?;
        profiles.sort_by_key(|p| p.order);
        let cat = Catalog {
            root,
            profiles,
            devices,
            systems,
            files: files.clone(),
        };
        cat.validate()?;
        Ok(cat)
    }

    pub fn device(&self, id: &str) -> Result<&Device> {
        self.devices.iter().find(|d| d.id == id).with_context(|| {
            let ids: Vec<_> = self.devices.iter().map(|d| d.id.as_str()).collect();
            format!("unknown device {id:?}; known: {}", ids.join(", "))
        })
    }

    pub fn profile(&self, id: &str) -> Result<&Profile> {
        self.profiles
            .iter()
            .find(|p| p.id == id)
            .with_context(|| format!("unknown profile {id:?}"))
    }

    /// Whether any device can be built with `profile`.
    pub fn profile_published(&self, profile: &str) -> bool {
        self.devices
            .iter()
            .any(|d| d.packages.contains_key(profile))
    }

    fn validate(&self) -> Result<()> {
        let mut folders = std::collections::HashSet::new();
        for s in &self.systems {
            // The card is case-insensitive and FAT-shaped: folders that
            // differ only by case, or carry illegal characters, would
            // collide or fail on the card.
            if s.folder.is_empty()
                || s.folder
                    .contains(['/', '\\', ':', '*', '?', '"', '<', '>', '|'])
                || s.folder.ends_with(['.', ' '])
                || s.folder == "."
                || s.folder == ".."
                || !folders.insert(s.folder.to_lowercase())
            {
                bail!("bad or duplicate system folder {:?}", s.folder);
            }
            for e in &s.extensions {
                if !e.starts_with('.')
                    || e.len() < 2
                    || !e[1..].bytes().all(|b| b.is_ascii_alphanumeric())
                {
                    bail!("system {}: bad extension {e:?}", s.folder);
                }
            }
        }
        let plain = |f: &str| !f.is_empty() && !f.contains(['/', '\\']) && f != "." && f != "..";
        let mut profile_ids = std::collections::HashSet::new();
        for p in &self.profiles {
            // Part of a job folder's name, and `clean` deletes in there.
            if !plain(&p.id) {
                bail!("profile {:?}: its id must be a plain name", p.id);
            }
            if !profile_ids.insert(&p.id) {
                bail!("duplicate profile {}", p.id);
            }
        }
        // Checked here, not only once a build or a flash gets to the field.
        let one_of = |d: &Device, what: &str, value: &str, known: &[&str]| -> Result<()> {
            if !known.contains(&value) {
                bail!(
                    "device {}: {what} {value:?} is not one of {}",
                    d.id,
                    known.join(", ")
                );
            }
            Ok(())
        };
        // Hashes are compared as text with the ones the engine computes.
        let sha = |s: &str| crate::util::normalize_sha256(s).as_deref() == Some(s);
        let mut seen = std::collections::HashSet::new();
        for d in &self.devices {
            if !plain(&d.id) {
                bail!("device {:?}: its id must be a plain name", d.id);
            }
            if !seen.insert(&d.id) {
                bail!("duplicate device {}", d.id);
            }
            one_of(d, "status", &d.status, STATUSES)?;
            one_of(d, "unlock route", &d.guides.unlock.route, UNLOCK_ROUTES)?;
            for u in &d.identify.usb {
                one_of(d, "USB mode", &u.mode, USB_MODES)?;
            }
            if !d.packages.is_empty() && d.source.is_none() {
                bail!("device {} has packages but no source firmware", d.id);
            }
            if let Some(f) = &d.flash {
                one_of(d, "flash method", &f.method, FLASH_METHODS)?;
                if f.wait_seconds == 0 {
                    bail!("device {}: flash wait_seconds must not be 0", d.id);
                }
                if !f.update.is_empty() && f.update_check.is_empty() {
                    bail!(
                        "device {}: update mode needs update_check (the entries an update relies on)",
                        d.id
                    );
                }
                // An update can't both write an entry and need the device to
                // hold it already. Flashing refuses such a plan too, but only
                // once a build exists; this refuses the catalog itself.
                if let Some(both) = f
                    .update
                    .iter()
                    .find(|u| f.update_check.iter().any(|c| c.eq_ignore_ascii_case(u)))
                {
                    bail!(
                        "device {}: {both} is in both update (written) and update_check (read back and compared)",
                        d.id
                    );
                }
                // Written, then erased: the image would be gone.
                if let Some(both) = f
                    .erase_full
                    .iter()
                    .find(|e| f.writes_full.iter().any(|w| w.eq_ignore_ascii_case(e)))
                {
                    bail!(
                        "device {}: {both} is in both writes_full and erase_full",
                        d.id
                    );
                }
                if f.method == "spd" && d.buildable() {
                    if f.writes_full.is_empty() {
                        bail!("device {}: flash recipe has no writes_full", d.id);
                    }
                    if !f.update.is_empty() && f.writes_update.is_empty() {
                        bail!("device {}: flash recipe has no writes_update", d.id);
                    }
                }
            }
            if let Some(l) = &d.linux {
                if let Some(s) = &l.image_sha256 {
                    if !sha(s) {
                        bail!(
                            "device {}: linux image_sha256 must be 64 lowercase hex digits",
                            d.id
                        );
                    }
                }
                if l.min_card_bytes < 1024 * 1024 * 1024 {
                    bail!("device {}: linux min_card_bytes is implausibly small", d.id);
                }
                if l.profiles.is_empty() {
                    bail!(
                        "device {}: linux.profiles is empty; name the profiles offered \
                         (Large/Ultra are not offered on RK3566 and H700)",
                        d.id
                    );
                }
                let mut seen_profiles = std::collections::HashSet::new();
                for p in &l.profiles {
                    if !crate::preseed::LINUX_PROFILES.contains(&p.as_str())
                        || !seen_profiles.insert(p)
                    {
                        bail!("device {}: unknown or duplicate linux profile {p:?}", d.id);
                    }
                }
                if let Some(img) = &l.image {
                    if l.image_sha256.is_none() {
                        bail!(
                            "device {}: linux image is published but linux image_sha256 \
                             is not set; a published image must be pinned by its hash",
                            d.id
                        );
                    }
                    if !plain(&img.file) || img.parts.iter().any(|x| !plain(&x.file)) {
                        bail!(
                            "device {}: linux image file names must be plain names",
                            d.id
                        );
                    }
                    if !img.parts.is_empty() && !img.urls.is_empty() {
                        bail!(
                            "device {}: the linux image has both urls and parts; the parts carry the urls",
                            d.id
                        );
                    }
                }
            }
            for (p, pkg) in &d.packages {
                self.profile(p)
                    .with_context(|| format!("device {}: package for unknown profile {p}", d.id))?;
                if !plain(&pkg.file) || pkg.parts.iter().any(|x| !plain(&x.file)) {
                    bail!("device {}: package file names must be plain names", d.id);
                }
                if !pkg.parts.is_empty() && !pkg.urls.is_empty() {
                    bail!(
                        "device {}: the {p} package has both urls and parts; the parts carry the urls",
                        d.id
                    );
                }
            }
            if let Some(src) = &d.source {
                one_of(d, "source kind", &src.kind, SOURCE_KINDS)?;
                let format = &src.container.format;
                one_of(d, "container format", format, CONTAINER_FORMATS)?;
                if !plain(&src.contains) || src.parts.iter().any(|a| !plain(&a.file)) {
                    bail!("device {}: source file names must be plain names", d.id);
                }
                for a in &src.parts {
                    if !sha(&a.sha256) {
                        bail!("artifact {}: sha256 must be 64 lowercase hex digits", a.id);
                    }
                }
                if !sha(&src.container.sha256) {
                    bail!(
                        "device {}: the source container's sha256 must be 64 lowercase hex digits",
                        d.id
                    );
                }
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bundled_systems_match_nanos_list() {
        // systems.yaml is generated from mods/nano-systems.txt by
        // installer/tools/gen_systems.py; this holds it current.
        let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("../../../../mods/nano-systems.txt");
        let text = std::fs::read_to_string(&path).unwrap();
        // Folder and extensions both: the extensions decide where ROMs
        // go, so a stale or hand-edited list must fail here, not only
        // in CI's `gen_systems.py --check`. The parsing mirrors the
        // generator: `exts=` once, comma-split, `.d64`/`.ciso` dropped
        // (another system's format; see the generator), duplicates out.
        let want: Vec<(String, Vec<String>)> = text
            .lines()
            .map(str::trim)
            .filter(|l| !l.is_empty() && !l.starts_with('#'))
            .map(|l| {
                let folder = l.split_whitespace().next().unwrap().to_string();
                let mut found = l.split_whitespace().filter_map(|w| w.strip_prefix("exts="));
                let mut exts: Vec<String> = Vec::new();
                if let Some(list) = found.next() {
                    assert!(found.next().is_none(), "{folder} lists exts= twice");
                    for e in list.split(',') {
                        if e.eq_ignore_ascii_case(".d64")
                            || e.eq_ignore_ascii_case(".ciso")
                            || exts.iter().any(|x| x == e)
                        {
                            continue;
                        }
                        exts.push(e.to_string());
                    }
                }
                (folder, exts)
            })
            .collect();
        let c = Catalog::bundled().unwrap();
        let got: Vec<(String, Vec<String>)> = c
            .systems
            .iter()
            .map(|s| (s.folder.clone(), s.extensions.clone()))
            .collect();
        assert_eq!(got, want);
    }

    #[test]
    fn bundled_catalog_loads() {
        let c = Catalog::bundled().unwrap();
        assert!(c.device("anbernic-rg-cube").is_ok());
        assert_eq!(
            c.profiles.iter().map(|p| p.id.as_str()).collect::<Vec<_>>(),
            ["light", "medium", "heavy"]
        );
    }

    /// A published Linux image with no pinned hash is refused: it
    /// would otherwise be written with no integrity check. No image
    /// published (the user chooses a file) needs no hash, and a
    /// published image with its hash loads.
    #[test]
    fn published_linux_image_requires_its_sha256() {
        let device = |linux: &str| {
            format!(
                "id: d\nname: Dev\nmaker: M\nsoc: S\ndisplay: \"1x1\"\n\
                 status: candidate\n\
                 hardware: {{ android_api: 0, armv82: false, vulkan: false, \
                 ram_gb: 2, gpu: g }}\n\
                 support: {{ build: candidate, boot: candidate, \
                 install: {{ linux: untested }} }}\n\
                 linux:\n{linux}\
                 guides: {{ unlock: {{ route: none, steps: [] }} }}\n"
            )
        };
        let load = |linux: &str| {
            Catalog::from_files(vec![
                ("catalog.yaml".into(), "version: t\nrelease: R\n".into()),
                ("devices/d.yaml".into(), device(linux)),
            ])
        };
        let image = "  image: { file: thimsy.img, approx_size: 1, \
                     urls: [\"https://example.invalid/thimsy.img\"] }\n  \
                     min_card_bytes: 4294967296\n  profiles: [small]\n";
        let err = load(image).unwrap_err();
        assert!(err.to_string().contains("image_sha256"), "{err}");
        // The same image pinned by its hash loads.
        let pinned = format!(
            "{image}  image_sha256: \"{}\"\n",
            "0123456789abcdef".repeat(4)
        );
        assert!(load(&pinned).is_ok());
        // No image published: no hash needed.
        assert!(load("  min_card_bytes: 4294967296\n  profiles: [small]\n").is_ok());
    }
}
