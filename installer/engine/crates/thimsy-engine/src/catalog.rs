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
    /// downloaded. Not checked.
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

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Step {
    pub title: String,
    pub body: String,
    #[serde(default)]
    pub link: Option<String>,
}

/// The only devices the `spd-t820` unlock may ever run for: the six
/// Anbernic Unisoc T820 (ums9620) models sharing the native tool's one
/// sequence. Catalog validation refuses `spd-t820` on any other
/// device, and the unlock path re-checks this list before launching
/// anything, so a catalog edit alone can't aim the T820 tool at an
/// incompatible device selected by mistake. The tool itself carries
/// the same list and refuses other `--device` ids.
pub const T820_UNLOCK_DEVICE_IDS: [&str; 6] = [
    "anbernic-rg-cube",
    "anbernic-rg-slide",
    "anbernic-rg406h",
    "anbernic-rg406v",
    "anbernic-rg476h",
    "anbernic-rg556",
];

/// One file of the unlock component, pinned by sha256.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct UnlockComponentFile {
    pub name: String,
    pub sha256: String,
}

/// The tool an `spd-t820` unlock runs: the published UnlockBootloader
/// package's `spd_dump`, bundled with the installer (its files are
/// committed under `installer/tools/unlock-t820/`; provenance in that
/// folder's README, design in docs/unlock-integration.md). `file` is
/// the executable's plain name (without the host's `.exe` suffix) in
/// the bundled `unlock-t820` tools folder, or in a folder the user
/// explicitly chose on the command line. `requires` names the
/// companion files that must sit beside it (the payloads its command
/// line loads, and the serial-transport DLL): the engine refuses,
/// naming the file, when one is missing. `files` pins every file of
/// the component by sha256 — the executable (named with its `.exe`
/// suffix, as bundled), each companion, and any payload the tool loads
/// by a name derived from its arguments (the `exec_addr` payload).
/// When `files` covers all of those the component is pinned: the
/// engine runs the bundled copy with no folder asked for, and a
/// user-chosen folder must match the pins unless the user explicitly
/// allows an unpinned component. Without full pins the engine only
/// runs a copy from a folder the user explicitly chose, and says so.
/// `args` is the command line, with `{wait_seconds}`,
/// `{component_dir}` and `{device}` filled in by the engine.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct UnlockComponent {
    pub file: String,
    #[serde(default)]
    pub args: Vec<String>,
    /// Companion files that must be in the same folder as `file`.
    #[serde(default)]
    pub requires: Vec<String>,
    /// Per-file sha256 pins (see above).
    #[serde(default)]
    pub files: Vec<UnlockComponentFile>,
}

impl UnlockComponent {
    /// The pin for `name` (Windows file names compare without case).
    pub fn pin_for(&self, name: &str) -> Option<&str> {
        self.files
            .iter()
            .find(|f| f.name.eq_ignore_ascii_case(name))
            .map(|f| f.sha256.as_str())
    }

    /// Whether every file the unlock needs is pinned: the executable
    /// (with its Windows `.exe` name, the bundled form), each required
    /// companion, each payload file the command line loads with `fdl`,
    /// and the payload `exec_addr` derives from its address. Catalog
    /// validation guarantees a non-empty `files` covers all of these,
    /// so this is also the bundled-component test.
    pub fn pinned(&self) -> bool {
        !self.files.is_empty()
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Unlock {
    pub route: String, // automated | guided | none
    /// How an automated unlock runs: "fastboot" (vendor-standard
    /// `fastboot flashing unlock`) or "spd-t820" (the Unisoc T820 unlock
    /// over the same sprdvcom driver flashing uses). Required when
    /// `route` is automated, absent otherwise: `automated` alone once
    /// meant fastboot for every device, which would have sent fastboot
    /// commands to a Unisoc device.
    #[serde(default)]
    pub method: Option<String>,
    /// Hosts where the automated unlock works. Other hosts fall back to
    /// `steps`. Required (non-empty) when automated.
    #[serde(default)]
    pub hosts: Vec<Host>,
    /// A locked unit of this device was unlocked end-to-end with the
    /// automated route. False ships labeled unvalidated, never as a
    /// silent promise (docs/native-unlock-tool.md).
    #[serde(default)]
    pub validated: bool,
    /// Seconds the unlock tool waits for the device to appear in
    /// download mode (spd-t820; the BootROM window is brief, so the tool
    /// is started first and the user plugs in after).
    #[serde(default)]
    pub wait_seconds: Option<u32>,
    /// The external unlock tool (spd-t820 only).
    #[serde(default)]
    pub component: Option<UnlockComponent>,
    /// Guided steps: the whole route when `route` is guided, and the
    /// fallback shown on hosts where an automated unlock doesn't run.
    #[serde(default)]
    pub steps: Vec<Step>,
}

impl Unlock {
    /// Whether the automated unlock runs on `host` (route automated and
    /// the host listed). Anywhere else the guided steps are the route.
    pub fn automated_on(&self, host: Host) -> bool {
        self.route == "automated" && self.hosts.contains(&host)
    }

    /// Seconds the spd-t820 tool waits for download mode.
    pub fn wait_seconds(&self) -> u32 {
        self.wait_seconds.unwrap_or(300)
    }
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

#[derive(Debug, Clone)]
pub struct Catalog {
    pub root: CatalogRoot,
    pub profiles: Vec<Profile>,
    pub devices: Vec<Device>,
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
            } else if name.starts_with("devices/") {
                devices.push(
                    serde_yaml::from_str::<Device>(text).with_context(|| format!("in {name}"))?,
                );
            }
        }
        let root = root.context("catalog.yaml is missing")?;
        profiles.sort_by_key(|p| p.order);
        let cat = Catalog {
            root,
            profiles,
            devices,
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
        let mut seen = std::collections::HashSet::new();
        let plain = |f: &str| !f.is_empty() && !f.contains(['/', '\\']) && f != "." && f != "..";
        for d in &self.devices {
            if !seen.insert(&d.id) {
                bail!("duplicate device {}", d.id);
            }
            if !d.packages.is_empty() && d.source.is_none() {
                bail!("device {} has packages but no source firmware", d.id);
            }
            if let Some(f) = &d.flash {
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
                if f.method == "spd" && d.buildable() {
                    if f.writes_full.is_empty() {
                        bail!("device {}: flash recipe has no writes_full", d.id);
                    }
                    if !f.update.is_empty() && f.writes_update.is_empty() {
                        bail!("device {}: flash recipe has no writes_update", d.id);
                    }
                }
            }
            // The unlock route decides what executes against the device,
            // so every part of it is checked here, not trusted: an unknown
            // route or method, or a method that doesn't match how the
            // device flashes, refuses the catalog itself.
            let u = &d.guides.unlock;
            match u.route.as_str() {
                "automated" => {
                    let method = u.method.as_deref().unwrap_or("");
                    if !matches!(method, "fastboot" | "spd-t820") {
                        bail!(
                            "device {}: an automated unlock needs method fastboot or spd-t820, not {method:?}",
                            d.id
                        );
                    }
                    let mut hosts = u.hosts.clone();
                    hosts.sort();
                    hosts.dedup();
                    if hosts.len() != u.hosts.len() || u.hosts.contains(&Host::Android) {
                        bail!(
                            "device {}: unlock hosts must list each desktop host once",
                            d.id
                        );
                    }
                    if u.hosts.is_empty() {
                        bail!(
                            "device {}: an automated unlock needs hosts (where it works; other hosts use the guided steps)",
                            d.id
                        );
                    }
                    let flash_method = d.flash.as_ref().map(|f| f.method.as_str());
                    // Candidate T820 siblings have no flash route yet;
                    // unlock support must not invent one. A flash
                    // route, when present, must be spd.
                    if method == "spd-t820" && flash_method.is_some() && flash_method != Some("spd")
                    {
                        bail!(
                            "device {}: an spd-t820 unlock needs flash method spd, not {flash_method:?}",
                            d.id
                        );
                    }
                    if method == "spd-t820" && !T820_UNLOCK_DEVICE_IDS.contains(&d.id.as_str()) {
                        bail!(
                            "device {}: an spd-t820 unlock is only for the six T820 devices ({}); this device isn't one",
                            d.id,
                            T820_UNLOCK_DEVICE_IDS.join(", ")
                        );
                    }
                    if method == "fastboot" && flash_method == Some("spd") {
                        bail!(
                            "device {}: a fastboot unlock can't be used on a device that flashes with spd",
                            d.id
                        );
                    }
                }
                "guided" | "none" => {
                    if u.method.is_some() || u.component.is_some() {
                        bail!(
                            "device {}: a {} unlock has no method or component; those are for an automated unlock",
                            d.id,
                            u.route
                        );
                    }
                }
                other => {
                    bail!(
                        "device {}: unlock route must be automated, guided or none, not {other:?}",
                        d.id
                    );
                }
            }
            if let Some(w) = u.wait_seconds {
                if !(30..=1800).contains(&w) {
                    bail!(
                        "device {}: unlock wait_seconds must be between 30 and 1800, not {w}",
                        d.id
                    );
                }
            }
            match (&u.method, &u.component) {
                (Some(m), Some(c)) if m == "spd-t820" => {
                    if !plain(&c.file) {
                        bail!(
                            "device {}: the unlock component file must be a plain name",
                            d.id
                        );
                    }
                    if c.args.is_empty() {
                        bail!(
                            "device {}: the unlock component needs args (its command line)",
                            d.id
                        );
                    }
                    let mut seen = std::collections::BTreeSet::new();
                    for r in &c.requires {
                        // Windows file names compare without case.
                        if !plain(r)
                            || r.eq_ignore_ascii_case(&c.file)
                            || !seen.insert(r.to_ascii_lowercase())
                        {
                            bail!(
                                "device {}: unlock component requires {r:?} must be a plain name, listed once, and not the component itself",
                                d.id
                            );
                        }
                    }
                    // Per-file pins: plain names, listed once, hashes
                    // well-formed. A pinned component must pin every
                    // payload the unlock loads — a partial pin list
                    // would let an unpinned payload run. The
                    // executable itself may be unpinned when it is
                    // built from source in CI (the native T820 tool);
                    // its provenance is the source tree, and the
                    // payloads it loads are what must not drift.
                    let mut pinned = std::collections::BTreeSet::new();
                    for f in &c.files {
                        if !plain(&f.name) || !pinned.insert(f.name.to_ascii_lowercase()) {
                            bail!(
                                "device {}: unlock component files {:?} must be a plain name, listed once",
                                d.id,
                                f.name
                            );
                        }
                        if f.sha256.len() != 64
                            || !f
                                .sha256
                                .bytes()
                                .all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
                        {
                            bail!(
                                "device {}: the unlock component file {:?} sha256 must be 64 lowercase hex digits",
                                d.id,
                                f.name
                            );
                        }
                    }
                    if !c.files.is_empty() {
                        let mut needed: Vec<String> = Vec::new();
                        needed.extend(c.requires.iter().cloned());
                        let mut args = c.args.iter();
                        while let Some(a) = args.next() {
                            match a.as_str() {
                                // `fdl <file> <addr>` loads <file>.
                                "fdl" => {
                                    if let Some(file) = args.next() {
                                        needed.push(file.clone());
                                    }
                                }
                                // `exec_addr <addr>` makes the tool load
                                // custom_exec_no_verify_<addr>.bin beside
                                // itself.
                                "exec_addr" => {
                                    if let Some(addr) = args.next() {
                                        needed.push(format!(
                                            "custom_exec_no_verify_{}.bin",
                                            addr.trim_start_matches("0x")
                                        ));
                                    }
                                }
                                _ => {}
                            }
                        }
                        for name in &needed {
                            if c.pin_for(name).is_none() {
                                bail!(
                                    "device {}: the pinned unlock component doesn't pin {name:?}; every file it loads must be pinned",
                                    d.id
                                );
                            }
                        }
                    }
                    for a in &c.args {
                        // Only the placeholders the engine fills in; a
                        // stray brace would reach the tool literally.
                        let mut rest = a.as_str();
                        while let Some(open) = rest.find('{') {
                            let Some(close) = rest[open..].find('}') else {
                                bail!(
                                    "device {}: unlock component arg {a:?} has an unclosed placeholder",
                                    d.id
                                );
                            };
                            let name = &rest[open + 1..open + close];
                            if !matches!(name, "wait_seconds" | "component_dir" | "device") {
                                bail!(
                                    "device {}: unlock component arg {a:?} uses unknown placeholder {{{name}}}",
                                    d.id
                                );
                            }
                            rest = &rest[open + close + 1..];
                        }
                        if rest.contains('}') {
                            bail!(
                                "device {}: unlock component arg {a:?} has a stray closing brace",
                                d.id
                            );
                        }
                    }
                    // The component is Thimsy's native tool, invoked
                    // for the selected device and confirmed by name:
                    // --device {device} --confirm-device {device}. A
                    // catalog that names another executable, omits the
                    // selection, or hardcodes a different model is
                    // refused, so the tool can only ever be aimed at
                    // the device the user selected.
                    if c.file != "thimsy-unlock-t820" {
                        bail!(
                            "device {}: the spd-t820 unlock component must be thimsy-unlock-t820, not {:?}",
                            d.id, c.file
                        );
                    }
                    let has_pair = |flag: &str| {
                        c.args
                            .windows(2)
                            .any(|w| w[0] == flag && w[1] == "{device}")
                    };
                    if !has_pair("--device") || !has_pair("--confirm-device") {
                        bail!(
                            "device {}: the unlock component args must pass --device {{device}} and --confirm-device {{device}} (the selected, confirmed model)",
                            d.id
                        );
                    }
                }
                (Some(m), None) if m == "spd-t820" => {
                    bail!(
                        "device {}: an spd-t820 unlock needs a component (the external unlock tool)",
                        d.id
                    );
                }
                (_, Some(_)) => {
                    bail!("device {}: only an spd-t820 unlock has a component", d.id);
                }
                _ => {}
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
                for a in &src.parts {
                    if a.sha256.len() != 64 || !a.sha256.chars().all(|c| c.is_ascii_hexdigit()) {
                        bail!("artifact {} has a malformed sha256", a.id);
                    }
                }
                let c = &src.container.sha256;
                if c.len() != 64 || !c.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f')) {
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
    fn bundled_catalog_loads() {
        let c = Catalog::bundled().unwrap();
        assert!(c.device("anbernic-rg-cube").is_ok());
        assert_eq!(
            c.profiles.iter().map(|p| p.id.as_str()).collect::<Vec<_>>(),
            ["light", "medium", "heavy"]
        );
    }
}
