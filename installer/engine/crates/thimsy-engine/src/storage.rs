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
//! wrote with its sha256. A pack-in is refreshed only when the card's copy
//! still matches the record (or is missing); a changed copy is the user's
//! and is kept and reported. Nothing is ever overwritten otherwise, and
//! nothing is deleted.

use crate::catalog::Catalog;
use crate::error::EngineError;
use crate::{Code, Reporter};
use anyhow::{bail, Context, Result};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::path::{Component, Path, PathBuf};

/// The record of what this job wrote, at the card root.
pub const RECORD: &str = ".thimsy-installer.json";

#[derive(Debug, Default, Serialize, Deserialize)]
struct Record {
    #[serde(default = "one")]
    version: u32,
    /// Card-relative path (`/` separated) -> sha256 of what was written.
    #[serde(default)]
    files: BTreeMap<String, String>,
}
fn one() -> u32 {
    1
}

#[derive(Debug, Default, Clone, Serialize)]
pub struct StorageReport {
    pub folders_made: Vec<String>,
    pub copied: Vec<String>,
    /// Already there, byte-identical: left alone.
    pub kept_identical: Vec<String>,
    /// There, but different from what the installer wrote (or never wrote):
    /// the user's file, kept.
    pub kept_changed: Vec<String>,
    /// ROMs that could not be placed (unknown or shared extension).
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

fn rel_string(root: &Path, p: &Path) -> Result<String> {
    let rel = p.strip_prefix(root).context("path escapes its root")?;
    let mut parts = Vec::new();
    for c in rel.components() {
        match c {
            Component::Normal(s) => parts.push(s.to_string_lossy().into_owned()),
            _ => bail!("path {} is not a plain relative path", p.display()),
        }
    }
    Ok(parts.join("/"))
}

/// Every regular file under `dir`, sorted, as (absolute, relative) pairs.
/// Symlinks are not followed and are skipped: a link on a card or in a
/// user's folder must not pull the job outside it.
fn walk_files(dir: &Path) -> Result<Vec<(PathBuf, String)>> {
    let mut out = Vec::new();
    let mut stack = vec![dir.to_path_buf()];
    while let Some(d) = stack.pop() {
        let mut entries: Vec<_> = std::fs::read_dir(&d)
            .with_context(|| format!("reading {}", d.display()))?
            .collect::<std::io::Result<_>>()?;
        entries.sort_by_key(|e| e.path());
        for e in entries {
            let ft = e.file_type()?;
            if ft.is_dir() {
                stack.push(e.path());
            } else if ft.is_file() {
                out.push((e.path(), rel_string(dir, &e.path())?));
            }
        }
    }
    out.sort_by(|a, b| a.1.cmp(&b.1));
    Ok(out)
}

/// Copies one file onto the card under the record rules. Returns which
/// bucket it fell in. Writes go to a temporary name, fsync, rename.
fn copy_recorded(
    root: &Path,
    src: &Path,
    rel: &str,
    record: &mut Record,
    dry_run: bool,
    rep: &Reporter,
) -> Result<CopyOutcome> {
    if rel == RECORD || rel.split('/').any(|p| p == ".." || p.is_empty()) {
        bail!("refusing to write {rel:?} on the card");
    }
    let dest = root.join(rel);
    let src_hash = crate::util::sha256_file(src, |_, _| {})?;
    if dest.is_file() {
        let cur = crate::util::sha256_file(&dest, |_, _| {})?;
        if cur == src_hash {
            record.files.insert(rel.to_string(), src_hash);
            return Ok(CopyOutcome::Identical);
        }
        // Refresh only our own unmodified file.
        if record.files.get(rel) != Some(&cur) {
            return Ok(CopyOutcome::KeptChanged);
        }
    } else if dest.exists() {
        return Ok(CopyOutcome::KeptChanged);
    }
    if !dry_run {
        if let Some(parent) = dest.parent() {
            std::fs::create_dir_all(parent)?;
        }
        let tmp = dest.with_extension("thimsy-partial");
        {
            let mut from = std::fs::File::open(src)?;
            let mut to = std::fs::File::create(&tmp)?;
            std::io::copy(&mut from, &mut to)?;
            to.sync_all()?;
        }
        // Read back before publishing: what lands is what was hashed.
        let written = crate::util::sha256_file(&tmp, |_, _| {})?;
        if written != src_hash {
            let _ = std::fs::remove_file(&tmp);
            return Err(EngineError::new(
                Code::VerifyFailed,
                format!("{rel} did not read back as written"),
            )
            .into());
        }
        std::fs::rename(&tmp, &dest)?;
        #[cfg(unix)]
        if let Some(parent) = dest.parent() {
            if let Ok(d) = std::fs::File::open(parent) {
                let _ = d.sync_all();
            }
        }
    }
    record.files.insert(rel.to_string(), src_hash);
    rep.progress_for("Writing {partition}", rel, 1, 1);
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

/// Which system a ROM belongs to: its parent folder's name when that is a
/// system, else a unique extension from Nano's list. `None` is reported,
/// never guessed (shared extensions like .zip/.iso included).
pub fn place_rom(cat: &Catalog, rel: &str) -> Option<String> {
    let parts: Vec<&str> = rel.split('/').collect();
    if parts.len() > 1 {
        let parent = parts[parts.len() - 2];
        if cat.systems.iter().any(|s| s.folder == parent) {
            return Some(parent.to_string());
        }
    }
    let name = parts.last().copied().unwrap_or(rel);
    let ext = name.rsplit_once('.').map(|(_, e)| format!(".{}", e.to_ascii_lowercase()))?;
    let hits: Vec<&str> = cat
        .systems
        .iter()
        .filter(|s| s.extensions.iter().any(|e| e.eq_ignore_ascii_case(&ext)))
        .map(|s| s.folder.as_str())
        .collect();
    match hits.as_slice() {
        [only] => Some(only.to_string()),
        _ => None,
    }
}

/// Runs the Prepare-storage job on a mounted card root.
pub fn prepare(cat: &Catalog, opts: &StorageOptions, rep: &Reporter) -> Result<StorageReport> {
    if !opts.root.is_dir() {
        return Err(EngineError::new(
            Code::BadInput,
            format!("{} is not a mounted card or drive", opts.root.display()),
        )
        .into());
    }
    let mut report = StorageReport::default();
    let mut record: Record = match std::fs::read_to_string(opts.root.join(RECORD)) {
        Ok(text) => serde_json::from_str(&text)
            .with_context(|| format!("{RECORD} on the card does not parse"))?,
        Err(_) => Record::default(),
    };

    rep.stage("storage_layout", "Preparing storage");
    for folder in layout_folders(cat) {
        let p = opts.root.join(&folder);
        if !p.is_dir() {
            if p.exists() {
                report.kept_changed.push(folder);
                continue;
            }
            if !opts.dry_run {
                std::fs::create_dir_all(&p)
                    .with_context(|| format!("making {folder} on the card"))?;
            }
            report.folders_made.push(folder);
        }
    }

    if let Some(packins) = &opts.packins {
        rep.stage("storage_copy", "Preparing storage");
        for (src, rel) in walk_files(packins)? {
            // Only the pack-in layout crosses: ROMs/ and ES-DE/.
            if !(rel.starts_with("ROMs/") || rel.starts_with("ES-DE/")) {
                continue;
            }
            let outcome = copy_recorded(&opts.root, &src, &rel, &mut record, opts.dry_run, rep)?;
            tally(&mut report, rel, outcome);
        }
    }

    if let Some(roms) = &opts.roms {
        rep.stage("storage_copy", "Preparing storage");
        for (src, rel) in walk_files(roms)? {
            let name = rel.rsplit('/').next().unwrap_or(&rel).to_string();
            match place_rom(cat, &rel) {
                Some(system) => {
                    let dest_rel = format!("ROMs/{system}/{name}");
                    let outcome =
                        copy_recorded(&opts.root, &src, &dest_rel, &mut record, opts.dry_run, rep)?;
                    tally(&mut report, dest_rel, outcome);
                }
                None => report.unplaced.push(rel),
            }
        }
    }

    if let Some(bios) = &opts.bios {
        rep.stage("storage_copy", "Preparing storage");
        for (src, rel) in walk_files(bios)? {
            let name = rel.rsplit('/').next().unwrap_or(&rel).to_string();
            let dest_rel = format!("bios/{name}");
            let outcome =
                copy_recorded(&opts.root, &src, &dest_rel, &mut record, opts.dry_run, rep)?;
            tally(&mut report, dest_rel, outcome);
        }
    }

    if !opts.dry_run {
        let text = serde_json::to_string_pretty(&record)?;
        crate::util::write_atomic(&opts.root.join(RECORD), text.as_bytes())?;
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
        }
    }

    #[test]
    fn layout_makes_every_system_folder_and_never_deletes() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(root.join("ROMs/nes")).unwrap();
        std::fs::write(root.join("ROMs/nes/mine.nes"), b"game").unwrap();
        let rep = Reporter::new(std::sync::Arc::new(crate::events::MemorySink::default()));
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
    }

    #[test]
    fn packins_refresh_only_the_installers_own_files() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        let pack = d.path().join("packins");
        std::fs::create_dir_all(pack.join("ROMs/gb")).unwrap();
        std::fs::write(pack.join("ROMs/gb/game.gb"), b"v1").unwrap();
        let rep = Reporter::new(std::sync::Arc::new(crate::events::MemorySink::default()));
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
        assert_eq!(std::fs::read(root.join("ROMs/gb/game.gb")).unwrap(), b"mine");
    }

    #[test]
    fn roms_sort_by_folder_then_unique_extension_only() {
        let (d, cat) = fixture();
        assert_eq!(place_rom(&cat, "nes/game.bin").as_deref(), Some("nes"));
        assert_eq!(place_rom(&cat, "game.n64").as_deref(), Some("n64"));
        // .iso is shared (PSP and PS2 list it): reported, not guessed.
        // .zip is listed only by n64 in Nano's list, so it places there;
        // systems without listed extensions never claim a file.
        assert_eq!(place_rom(&cat, "game.iso"), None);
        assert_eq!(place_rom(&cat, "notes.txt"), None);
        let _ = d;
    }

    #[test]
    fn dry_run_writes_nothing() {
        let (d, cat) = fixture();
        let root = d.path().join("card");
        std::fs::create_dir_all(&root).unwrap();
        let rep = Reporter::new(std::sync::Arc::new(crate::events::MemorySink::default()));
        let mut o = opts(&root);
        o.dry_run = true;
        let r = prepare(&cat, &o, &rep).unwrap();
        assert!(!r.folders_made.is_empty());
        assert!(!root.join("ROMs").exists());
        assert!(!root.join(RECORD).exists());
    }
}
