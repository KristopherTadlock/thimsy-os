//! Build jobs: resolve → fetch → extract → assemble → validate → publish,
//! journaled so an interrupted build resumes from the last finished stage.

use crate::archive::Span;
use crate::catalog::{Artifact, Catalog, Device, Source};
use crate::error::{Code, EngineError};
use crate::events::Reporter;
use crate::fetch::{Cache, OnServer};
use crate::host::Host;
use crate::lp::Super;
use crate::package::{self, Op, Package};
use crate::resolve;
use crate::{archive, delta, pac, tools, util};
use anyhow::{bail, Context, Result};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::fs::{self, File, OpenOptions};
use std::io::Read;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone)]
pub struct BuildOptions {
    pub device: String,
    pub profile: String,
    pub workspace: PathBuf,
    pub imports: Vec<PathBuf>,
    pub overrides: Vec<(String, String)>,
    pub host: Host,
    /// Delete the downloads once the build is finished. A build that fails
    /// keeps them, so the next try doesn't need the network.
    pub delete_downloads: bool,
    pub package: PackageChoice,
}

/// Which package a build uses when an earlier one downloaded it and the
/// server has a newer one of the same name by now.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub enum PackageChoice {
    /// Stop with `newer_package`, for the user to say.
    #[default]
    Ask,
    /// The one that is here; the server isn't asked.
    Cached,
    /// The newer one.
    Newest,
}

/// Free-space check for a build, counting what is already here: downloads in
/// the cache, and files of the job the build uses or replaces.
#[derive(Debug, Clone, Serialize)]
pub struct SpaceCheck {
    #[serde(rename = "type")]
    pub kind: &'static str,
    pub need: u64,
    /// Free bytes on the workspace's drive (0 when it couldn't be checked).
    pub free: u64,
    pub ok: bool,
    /// Why `ok` is false: `fat32`, `probe_failed` or `not_enough_space`.
    pub reason: Option<&'static str>,
    /// What to do about it (translated), when `ok` is false.
    pub hint: Option<String>,
    pub build_need: u64,
    pub flash_need: u64,
    /// Download bytes already in the cache (unfinished downloads too).
    pub cached: u64,
    /// Download bytes the picked files (`--import`) and the Thimsy build
    /// shipped with the installer stand in for.
    pub imported: u64,
    /// Every download this build uses, per the catalog.
    pub downloads: u64,
}

/// What of a build's downloads is here already, in download bytes. Each
/// file counts once, for the copy `build` takes.
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
struct OnHand {
    /// In the cache.
    cached: u64,
    /// The user's files, used where they are (never copied).
    in_place: u64,
    /// The user's files, copied into the cache.
    copied: u64,
}

/// Where a build's Thimsy package is.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum PackageAt {
    /// Files the user picked: the package, or its parts in order.
    Picked(Vec<PathBuf>),
    /// Found by name in an import folder or the app's `thimsy-build` folder.
    Folder(Vec<PathBuf>),
    /// Downloaded into the cache by an earlier run.
    Cached(Vec<PathBuf>),
    /// To be downloaded from the catalog's address.
    Download,
}

/// Where the package for `profile` comes from, in the order `build` looks:
/// the picked files (see [`crate::fetch::picked_package`]; once any picked
/// file is taken for the package, it never comes from anywhere else), then
/// `folders` by name, then `cache_dir`, else the download.
pub fn locate_package(
    d: &Device,
    profile: &str,
    imports: &[PathBuf],
    folders: &[PathBuf],
    cache_dir: Option<&Path>,
) -> Result<PackageAt> {
    let picked = crate::fetch::picked_package(d.source.as_ref(), imports)?;
    if !picked.is_empty() {
        return Ok(PackageAt::Picked(picked));
    }
    let pkg = d.packages.get(profile);
    if let Some(found) = crate::fetch::package_in_folders(folders, &d.id, profile, pkg)? {
        return Ok(PackageAt::Folder(found));
    }
    if let (Some(dir), Some(pkg)) = (cache_dir, pkg) {
        if let Some(found) = crate::fetch::cached_package(dir, pkg) {
            return Ok(PackageAt::Cached(found));
        }
    }
    Ok(PackageAt::Download)
}

fn total_len(paths: &[PathBuf]) -> u64 {
    paths
        .iter()
        .map(|p| fs::metadata(p).map_or(0, |m| m.len()))
        .sum()
}

/// The size of the file at `path`, 0 when there is none.
fn len_of(path: &Path) -> u64 {
    fs::metadata(path)
        .ok()
        .filter(|m| m.is_file())
        .map_or(0, |m| m.len())
}

/// Which downloads of a build aren't needed any more, the way `build` looks
/// for them: the unpacked official firmware, which makes its download parts
/// unnecessary; else each part in the cache, or by name and size among
/// `imports`, copied into the cache; and the package, `at`. What an
/// unfinished download has counts too: it's continued, or removed first.
fn on_hand(
    d: &Device,
    pkg: Option<&crate::catalog::Package>,
    at: Option<&PackageAt>,
    imports: &[PathBuf],
    cache_dir: &Path,
) -> OnHand {
    let mut r = OnHand::default();
    let partial = |file: &str| len_of(&cache_dir.join(format!("{file}.partial")));
    if let Some(src) = &d.source {
        if crate::fetch::find_unpacked(imports, &src.contains, src.container.size).is_some() {
            r.in_place += src.parts.iter().map(|p| p.size).sum::<u64>();
        } else {
            for p in &src.parts {
                if len_of(&cache_dir.join(&p.file)) == p.size {
                    r.cached += p.size;
                } else if crate::fetch::find_in(imports, &p.file, p.size).is_some() {
                    r.copied += p.size;
                } else {
                    r.cached += partial(&p.file).min(p.size);
                }
            }
        }
    }
    match (at, pkg) {
        (Some(PackageAt::Picked(f) | PackageAt::Folder(f)), _) => r.in_place += total_len(f),
        (Some(PackageAt::Cached(f)), _) => r.cached += total_len(f),
        (Some(PackageAt::Download), Some(pkg)) => {
            let here: u64 = crate::fetch::package_files(pkg)
                .into_iter()
                .map(|f| match crate::fetch::downloaded(cache_dir, f) {
                    Some(path) => len_of(&path),
                    None => partial(f),
                })
                .sum();
            r.cached += here.min(pkg.approx_size);
        }
        _ => {}
    }
    r
}

/// Room a job's folder already takes that its next build doesn't need anew:
/// the working image a stopped run left (used, or removed before another is
/// unpacked), and what the finished image replaces (the last image, and the
/// partitions unpacked from it).
fn job_leftovers(job: &Path, src: &Source, output: &str) -> (u64, u64) {
    let working = job.join("work").join(&src.contains);
    let work = len_of(&working) + len_of(&working.with_extension("partial"));
    let flash = job.join("flash");
    let unpacked = dir_size(&flash).saturating_sub(dir_size(&flash.join("backup")));
    (work, len_of(&job.join("out").join(output)) + unpacked)
}

/// The largest single file a build of `profile` writes (FAT32 can't hold
/// one over 4 GiB).
fn largest_file(d: &Device, profile: &str) -> u64 {
    let mut sizes: Vec<u64> = Vec::new();
    if let Some(src) = &d.source {
        sizes.extend(src.parts.iter().map(|a| a.size));
        sizes.push(src.container.size);
    }
    if let Some(pkg) = d.packages.get(profile) {
        sizes.push(pkg.approx_size / pkg.parts.len().max(1) as u64);
    }
    sizes.into_iter().max().unwrap_or(0)
}

pub fn check_space(
    cat: &Catalog,
    device: &str,
    profile: &str,
    workspace: &Path,
    imports: &[PathBuf],
    delete_downloads: bool,
) -> Result<SpaceCheck> {
    space_for(
        cat,
        device,
        profile,
        workspace,
        imports,
        delete_downloads,
        None,
    )
}

/// [`check_space`]; with `newer`, for a build that downloads a newer package
/// of that size although one is in the cache.
fn space_for(
    cat: &Catalog,
    device: &str,
    profile: &str,
    workspace: &Path,
    imports: &[PathBuf],
    delete_downloads: bool,
    newer: Option<u64>,
) -> Result<SpaceCheck> {
    let d = cat.device(device)?;
    let mut sp = resolve::space(d, profile);
    let cache_dir = workspace.join("cache");
    // Where `build` looks: the imports, then the build shipped with the app.
    let mut places = imports.to_vec();
    places.extend(bundled_build_dirs());
    let folders: Vec<PathBuf> = places.iter().filter(|p| p.is_dir()).cloned().collect();
    // The package's real size once it's here or the server said it; until
    // then the catalog's estimate. (Problems with it are for `build` to
    // report.)
    let at = locate_package(d, profile, imports, &folders, Some(&cache_dir)).ok();
    let pkg = d.packages.get(profile);
    let size = newer.or(match &at {
        Some(PackageAt::Picked(f) | PackageAt::Folder(f) | PackageAt::Cached(f)) => {
            Some(total_len(f))
        }
        _ => None,
    });
    if let Some(size) = size {
        let approx = pkg.map_or(0, |p| p.approx_size);
        sp.downloads = sp.downloads - approx.min(sp.downloads) + size;
    }
    // The package that is replaced stays until the newer one is here: it
    // saves nothing. What a stopped download got of the newer one does.
    let at = at.filter(|_| newer.is_none());
    let mut here = on_hand(d, pkg, at.as_ref(), &places, &cache_dir);
    if let (Some(size), Some(pkg)) = (newer, pkg) {
        let begun: u64 = crate::fetch::package_files(pkg)
            .into_iter()
            .map(|f| len_of(&cache_dir.join(format!("{f}.partial"))))
            .sum();
        here.cached += begun.min(size);
    }
    let cached = here.cached.min(sp.downloads);
    // Picked files used in place take no room; copies of them do (counted
    // like downloads, but not as cached).
    let in_place = here.in_place.min(sp.downloads - cached);
    let (mut build_need, mut flash_need) = sp.need(cached, in_place, delete_downloads);
    if let Some(src) = &d.source {
        let job = job_dir(workspace, &d.id, profile);
        let (work, replaced) = job_leftovers(&job, src, &output_name(d, profile));
        let work = work.min(sp.image);
        build_need = build_need.saturating_sub(work + work / 20);
        flash_need = flash_need.saturating_sub(work.saturating_add(replaced));
    }
    let need = build_need.max(flash_need);
    let (free, reason, hint) = match crate::disk::probe(workspace) {
        Err(_) => (
            0,
            Some("probe_failed"),
            Some("The free space on this drive couldn't be checked. Choose another folder for the workspace."),
        ),
        Ok(p) if p.fat32 && largest_file(d, profile) > crate::disk::FAT32_MAX_FILE => (
            p.free,
            Some("fat32"),
            Some("This drive is formatted as FAT32, which can't hold files over 4 GB. Choose a workspace on another drive (NTFS, exFAT, APFS or ext4)."),
        ),
        Ok(p) if p.free < need => (
            p.free,
            Some("not_enough_space"),
            Some("Choose a workspace on a drive with more free space (not FAT32), or free some space."),
        ),
        Ok(p) => (p.free, None, None),
    };
    Ok(SpaceCheck {
        kind: "space",
        need,
        free,
        ok: reason.is_none(),
        reason,
        hint: hint.map(crate::i18n::tr),
        build_need,
        flash_need,
        cached,
        imported: here.in_place + here.copied,
        downloads: sp.downloads,
    })
}

/// The error `build` fails with when `check_space` says no.
fn space_error(workspace: &Path, sc: &SpaceCheck) -> anyhow::Error {
    match sc.reason {
        Some("fat32") => EngineError::new(
            Code::BadInput,
            format!(
                "{} is on a FAT32 drive, which can't hold the {} firmware image (files over 4 GB)",
                workspace.display(),
                util::human_bytes(sc.need)
            ),
        )
        .hint("This drive is formatted as FAT32, which can't hold files over 4 GB. Choose a workspace on another drive (NTFS, exFAT, APFS or ext4).")
        .into(),
        Some("probe_failed") => EngineError::new(
            Code::BadInput,
            format!("the free space in {} couldn't be checked", workspace.display()),
        )
        .hint("The free space on this drive couldn't be checked. Choose another folder for the workspace.")
        .into(),
        _ => not_enough(workspace, sc.need, sc.free),
    }
}

fn not_enough(workspace: &Path, need: u64, free: u64) -> anyhow::Error {
    EngineError::new(
        Code::NotEnoughSpace,
        format!(
            "{} needs about {} free; only {} is available",
            workspace.display(),
            util::human_bytes(need),
            util::human_bytes(free)
        ),
    )
    .hint("Choose a workspace on a drive with more free space (not FAT32), or free some space.")
    .into()
}

/// What `build` stops with when the server has a newer package, of `size`
/// bytes, than the one in the cache.
fn newer_package_error(file: &str, size: u64) -> anyhow::Error {
    let size = util::human_bytes(size);
    EngineError::new(
        Code::NewerPackage,
        format!(
            "the server has a newer {file} ({size}) than the one downloaded earlier; build with --package newest or --package cached"
        ),
    )
    .hint("Thimsy was released again after you downloaded it. Download the newer package ({size}), or use the one you already have.")
    .fill("{size}", size)
    .into()
}

pub(crate) fn not_enough_space(workspace: &Path, need: u64, free: u64) -> anyhow::Error {
    not_enough(workspace, need, free)
}

/// Held while a command changes a workspace (build, flash, clean): an
/// exclusive lock on `<workspace>/.thimsy.lock`, released when dropped
/// (or when the engine exits, however it ends).
#[derive(Debug)]
pub struct WorkspaceLock {
    _file: File,
}

/// Name of the lock file in a workspace.
pub const LOCK_FILE: &str = ".thimsy.lock";

/// Takes an exclusive lock on the file at `path` (made when it isn't
/// there), held until the file is closed: so also when the engine crashes,
/// is killed or loses power. `None`: another run holds it.
pub(crate) fn lock_file(path: &Path) -> Result<Option<File>> {
    let file = OpenOptions::new()
        .create(true)
        .truncate(false)
        .read(true)
        .write(true)
        .open(path)
        .with_context(|| format!("opening {}", path.display()))?;
    // A lock just released may still be held for a moment by a process
    // that was being started as it was dropped (fork copies descriptors
    // until exec closes them): retry briefly before calling it busy.
    let mut tries = 0;
    let got = loop {
        match fs4::FileExt::try_lock(&file) {
            Err(fs4::TryLockError::WouldBlock) if tries < 20 => {
                tries += 1;
                std::thread::sleep(std::time::Duration::from_millis(100));
            }
            r => break r,
        }
    };
    match got {
        Ok(()) => Ok(Some(file)),
        Err(fs4::TryLockError::WouldBlock) => Ok(None),
        Err(fs4::TryLockError::Error(e)) => {
            Err(e).with_context(|| format!("locking {}", path.display()))
        }
    }
}

/// Takes the workspace lock, or fails with `busy` when another run holds it.
pub fn lock_workspace(workspace: &Path) -> Result<WorkspaceLock> {
    fs::create_dir_all(workspace).with_context(|| format!("creating {}", workspace.display()))?;
    match lock_file(&workspace.join(LOCK_FILE))? {
        Some(file) => Ok(WorkspaceLock { _file: file }),
        None => Err(EngineError::new(
            Code::Busy,
            format!(
                "another Thimsy Installer task is using {}",
                workspace.display()
            ),
        )
        .hint("Another Thimsy Installer task is using this workspace. Wait for it to finish, or close the other installer window.")
        .into()),
    }
}

/// The workspace a job folder belongs to (`<workspace>/jobs/<job>`), or the
/// folder itself when it isn't laid out that way.
pub fn workspace_of(job: &Path) -> PathBuf {
    match job.parent() {
        Some(jobs) if jobs.file_name().is_some_and(|n| n == "jobs") => jobs
            .parent()
            .map(Path::to_path_buf)
            .unwrap_or_else(|| job.to_path_buf()),
        _ => job.to_path_buf(),
    }
}

/// Written to `<job>/job.json` when a build finishes; `flash` reads it.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct JobRecord {
    pub engine: String,
    pub catalog: String,
    pub device: String,
    pub profile: String,
    pub overrides: Vec<(String, String)>,
    pub image: PathBuf,
    pub bytes: u64,
    pub sha256: String,
    pub matches_reference: Option<bool>,
    /// The sha256 the package's manifest says the build must produce
    /// (absent in jobs from earlier engines, which can't be flashed).
    #[serde(default)]
    pub reference_sha256: Option<String>,
    /// The package's Thimsy release, when its manifest names it.
    #[serde(default)]
    pub release: Option<String>,
    /// sha256 of every PAC entry with data, so the partitions unpacked for
    /// flashing can be checked one by one before they're written (absent
    /// in jobs from earlier engines).
    #[serde(default)]
    pub entries: Vec<EntryHash>,
}

/// One PAC entry of a finished image.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct EntryHash {
    pub index: usize,
    pub id: String,
    pub size: u64,
    pub sha256: String,
}

/// The image's sha256 and each data entry's, in one pass over the file.
pub fn hash_image(
    path: &Path,
    progress: &mut dyn FnMut(u64, u64),
) -> Result<(String, Vec<EntryHash>)> {
    let p = pac::Pac::open(path)?;
    let with_data: Vec<&pac::Entry> = p.entries.iter().filter(|e| e.size > 0).collect();
    let ranges: Vec<(u64, u64)> = with_data.iter().map(|e| (e.offset, e.size)).collect();
    let (whole, parts) = util::sha256_with_ranges(path, &ranges, progress)?;
    let entries = with_data
        .iter()
        .zip(parts)
        .map(|(e, sha256)| EntryHash {
            index: e.index,
            id: e.id.clone(),
            size: e.size,
            sha256,
        })
        .collect();
    Ok((whole, entries))
}

#[derive(Debug, Default, Serialize, Deserialize)]
struct State {
    extracted: bool,
    assembling: bool,
}

/// The Thimsy build shipped with the installer: a `thimsy-build` folder next
/// to the engine, one level up (next to the app), or next to the macOS
/// `.app` bundle the engine is inside. Searched before downloading, like an
/// import folder.
pub fn bundled_build_dirs() -> Vec<PathBuf> {
    let mut out = Vec::new();
    if let Ok(dir) = std::env::var("THIMSY_BUILD_DIR") {
        out.push(PathBuf::from(dir));
    }
    if let Ok(exe) = std::env::current_exe() {
        out.extend(build_dirs_near(&exe).into_iter().filter(|c| c.is_dir()));
    }
    out
}

/// Where a `thimsy-build` folder may sit for an engine at `exe`.
pub fn build_dirs_near(exe: &Path) -> Vec<PathBuf> {
    let mut out = Vec::new();
    if let Some(dir) = exe.parent() {
        out.push(dir.join("thimsy-build"));
        out.push(dir.join("..").join("thimsy-build"));
    }
    let app = exe
        .ancestors()
        .skip(1)
        .find(|a| a.extension().is_some_and(|x| x.eq_ignore_ascii_case("app")));
    if let Some(folder) = app.and_then(Path::parent) {
        out.push(folder.join("thimsy-build"));
    }
    out
}

/// Fetches and unpacks a device's official source firmware into `dest`
/// (maintainer tooling: the input of `dev pack`).
pub fn prepare_source(
    cat: &Catalog,
    device: &str,
    workspace: &Path,
    imports: &[PathBuf],
    rep: &Reporter,
) -> Result<PathBuf> {
    let d = cat.device(device)?;
    let src = d.source.as_ref().context("device has no source firmware")?;
    let _lock = lock_workspace(workspace)?;
    let out_dir = workspace.join("source");
    fs::create_dir_all(&out_dir)?;
    let out = out_dir.join(&src.contains);
    if fs::metadata(&out).is_ok_and(|m| m.len() == src.container.size)
        && util::sha256_file(&out, |_, _| {})? == src.container.sha256
    {
        return Ok(out);
    }
    let cache = Cache::new(workspace.join("cache"), imports.to_vec())?;
    let mut parts = Vec::new();
    for p in &src.parts {
        parts.push(cache.get(p, rep)?);
    }
    let tmp = out.with_extension("partial");
    archive::extract_one(
        &parts,
        src.password.as_deref(),
        &src.contains,
        &tmp,
        &mut |d, t| rep.progress_for("Unpacking {file}", &src.contains, d, t),
    )?;
    if util::sha256_file(&tmp, |_, _| {})? != src.container.sha256 {
        bail!(
            "unpacked {} doesn't match the catalog's sha256",
            src.contains
        );
    }
    fs::rename(&tmp, &out)?;
    Ok(out)
}

pub fn job_dir(workspace: &Path, device: &str, profile: &str) -> PathBuf {
    workspace.join("jobs").join(format!("{device}-{profile}"))
}

fn load_state(dir: &Path) -> State {
    fs::read(dir.join("state.json"))
        .ok()
        .and_then(|b| serde_json::from_slice(&b).ok())
        .unwrap_or_default()
}

fn save_state(dir: &Path, s: &State) -> Result<()> {
    util::write_atomic(&dir.join("state.json"), &serde_json::to_vec_pretty(s)?)
}

pub fn output_name(d: &Device, profile: &str) -> String {
    format!("{}-thimsy-{profile}.pac", d.id)
}

/// Whether the file at `path` is the official firmware `src` names.
fn is_source(path: &Path, src: &Source, rep: &Reporter) -> bool {
    if len_of(path) != src.container.size {
        return false;
    }
    let sha = util::sha256_file(path, |d, t| {
        rep.progress("Checking the unpacked firmware", d, t)
    });
    sha.is_ok_and(|sha| sha == src.container.sha256)
}

/// Writes the official firmware to `tmp`, from the user's unpacked copy or
/// from its download `parts`, and checks it against the catalog.
fn unpack_source(
    src: &Source,
    unpacked: Option<&Path>,
    parts: &[PathBuf],
    tmp: &Path,
    rep: &Reporter,
) -> Result<()> {
    match (unpacked, src.kind.as_str()) {
        (Some(from), _) => {
            rep.info(format!("Using {}", from.display()));
            let mut i = File::open(from).with_context(|| format!("opening {}", from.display()))?;
            let mut o = File::create(tmp)?;
            let n = src.container.size;
            util::copy_exact(&mut i, &mut o, n, &mut |d| {
                rep.progress("Copying the firmware", d, n)
            })
            .with_context(|| format!("copying {} to {}", from.display(), tmp.display()))?;
        }
        (None, "archive7z") => {
            archive::extract_one(
                parts,
                src.password.as_deref(),
                &src.contains,
                tmp,
                &mut |d, t| rep.progress_for("Unpacking {file}", &src.contains, d, t),
            )?;
        }
        (None, "file") => {
            let part = parts
                .first()
                .context("the catalog names no file for this firmware")?;
            let mut i = File::open(part).with_context(|| format!("opening {}", part.display()))?;
            let mut o = File::create(tmp)?;
            let n = i.metadata()?.len();
            util::copy_exact(&mut i, &mut o, n, &mut |d| {
                rep.progress("Copying the firmware", d, n)
            })
            .with_context(|| format!("copying {} to {}", part.display(), tmp.display()))?;
        }
        (None, k) => bail!("unknown source kind {k}"),
    }
    let got = util::sha256_file(tmp, |d, t| {
        rep.progress("Checking the unpacked firmware", d, t)
    })?;
    if got != src.container.sha256 {
        let want = &src.container.sha256;
        // The user's own copy is found again on every try: it's named, and
        // without it the firmware is downloaded.
        if let Some(from) = unpacked {
            return Err(EngineError::new(
                Code::HashMismatch,
                format!("{} has sha256 {got}, expected {want}", from.display()),
            )
            .hint("The file is damaged or a different version. Delete it and download again.")
            .into());
        }
        return Err(EngineError::new(
            Code::HashMismatch,
            format!(
                "the unpacked {} has sha256 {got}, expected {want}",
                src.contains
            ),
        )
        .into());
    }
    Ok(())
}

/// `e`, or `not_enough_space` when it came from the drive of `workspace`
/// filling up: the space check is made only once, before anything is written,
/// and something else may take the room meanwhile.
pub(crate) fn told_if_full(e: anyhow::Error, workspace: &Path) -> anyhow::Error {
    if !crate::fetch::drive_full(&e) {
        return e;
    }
    EngineError::new(
        Code::NotEnoughSpace,
        format!("the drive of {} is full: {e:#}", workspace.display()),
    )
    .hint("Choose a workspace on a drive with more free space (not FAT32), or free some space.")
    .into()
}

pub fn build(cat: &Catalog, opts: &BuildOptions, rep: &Reporter) -> Result<JobRecord> {
    build_image(cat, opts, rep).map_err(|e| told_if_full(e, &opts.workspace))
}

fn build_image(cat: &Catalog, opts: &BuildOptions, rep: &Reporter) -> Result<JobRecord> {
    rep.stage("plan", "Checking the plan");
    // One run at a time per workspace, for the whole build.
    let _lock = lock_workspace(&opts.workspace)?;
    if !opts.overrides.is_empty() {
        // `resolve` shows them, but no build step applies them yet.
        return Err(EngineError::new(
            Code::BadInput,
            "custom settings (--set) aren't supported by this version yet; build without them",
        )
        .into());
    }
    let plan = resolve::resolve(cat, &opts.device, &opts.profile, &opts.overrides, opts.host)?;
    if !plan.available {
        return Err(EngineError::new(
            Code::ProfileUnavailable,
            plan.unavailable_reason.clone().unwrap_or_default(),
        )
        .into());
    }
    if let Some(msg) = &plan.host_message {
        rep.warn(format!(
            "{msg} The image will still be built so you can finish on another computer."
        ));
    }
    let d = cat.device(&opts.device)?;
    let src = d.source.as_ref().context("device has no source firmware")?;
    let pkg = d
        .packages
        .get(&opts.profile)
        .context("no package for this profile")?;
    let cache_dir = opts.workspace.join("cache");
    let mut imports = opts.imports.clone();
    imports.extend(bundled_build_dirs());
    let folders: Vec<PathBuf> = imports.iter().filter(|p| p.is_dir()).cloned().collect();
    let want = package::Want {
        device: &d.id,
        profile: &opts.profile,
        source_sha256: &src.container.sha256,
        source_name: &src.contains,
    };
    let open = |paths: &[PathBuf], what: &str| -> Result<Package> {
        let spans = paths
            .iter()
            .map(|p| Span::whole(p))
            .collect::<Result<Vec<_>>>()?;
        Package::open(&spans, what, &want)
    };
    // A package on hand is opened (not yet hashed) at once: a wrong file is
    // reported before anything else is checked or downloaded.
    let (mut local, from) =
        match locate_package(d, &opts.profile, &opts.imports, &folders, Some(&cache_dir))? {
            PackageAt::Picked(p) => (Some(p), From::Picked),
            PackageAt::Folder(p) => (Some(p), From::Folder),
            PackageAt::Cached(p) => (Some(p), From::Download),
            PackageAt::Download => (None, From::Download),
        };
    // The one an earlier build downloaded, unless the server has a newer one
    // by now: then the user says which, once for this build. Without an
    // answer from the server it's the one that is here.
    let mut newer = None;
    if from == From::Download && local.is_some() && opts.package != PackageChoice::Cached {
        let cache = Cache::new(cache_dir.clone(), Vec::new())?;
        newer = match (cache.compare_with_server(pkg, rep), opts.package) {
            (OnServer::Newer(size), PackageChoice::Newest) => Some(size),
            (OnServer::Newer(size), _) => return Err(newer_package_error(&pkg.file, size)),
            // The user was told of it and wants it: the download says what
            // is wrong with the connection.
            (OnServer::Unknown, PackageChoice::Newest) => Some(pkg.approx_size),
            _ => None,
        };
    }
    let mut opened = None;
    if let (Some(paths), From::Picked | From::Folder) = (&local, from) {
        let what = describe_package(paths, from, &opts.imports);
        let p = open(paths, &what).map_err(|e| name_next_part(e, paths))?;
        opened = Some((p, what));
    }
    let dir = job_dir(&opts.workspace, &d.id, &opts.profile);
    let work = dir.join("work");
    let out_dir = dir.join("out");
    fs::create_dir_all(&work)?;
    fs::create_dir_all(&out_dir)?;
    let final_path = out_dir.join(output_name(d, &opts.profile));
    let working = work.join(&src.contains);

    // Disk space: what's still missing must fit, with headroom. Checked
    // before anything is downloaded or written.
    let cache = Cache::new(cache_dir, imports)?;
    // The unpacked official firmware in an import folder saves downloading
    // and unpacking it (checked by size now, by sha256 once copied).
    let unpacked = crate::fetch::find_unpacked(&cache.imports, &src.contains, src.container.size);
    let sc = space_for(
        cat,
        &d.id,
        &opts.profile,
        &opts.workspace,
        &opts.imports,
        opts.delete_downloads,
        newer,
    )?;
    rep.info(format!(
        "Needs about {} free in {}; {} available",
        util::human_bytes(sc.need),
        opts.workspace.display(),
        util::human_bytes(sc.free)
    ));
    if !sc.ok {
        return Err(space_error(&opts.workspace, &sc));
    }

    rep.stage("fetch", "Downloading");
    // The package first, checked against its own manifest, so a wrong or
    // damaged one stops the build before the firmware is downloaded.
    let downloaded = from == From::Download;
    let checked = match opened {
        Some((p, what)) => p.verify(&what, false, rep).map(|()| (p, what)),
        None => {
            let paths = match local.take() {
                Some(p) if newer.is_none() => p,
                // Opened before it takes the place of the one that is here:
                // it may need a newer installer than this one.
                Some(old) => {
                    let what = describe_package(&old, from, &[]);
                    let usable = |p: &Path| open(&[p.to_path_buf()], &what).map(|_| ());
                    cache.replace_package(pkg, rep, &usable)?
                }
                None => cache.download_package(pkg, rep)?,
            };
            let what = describe_package(&paths, from, &[]);
            open(&paths, &what)
                .and_then(|p| p.verify(&what, true, rep).map(|()| (p, what)))
                .inspect_err(|e| {
                    // One for a newer installer stays: that installer uses
                    // it, and until then no try downloads it again.
                    if !package::is_for_newer_installer(e) {
                        let _ = cache.forget_package(pkg);
                    }
                })
        }
    };
    let (package, what) = checked?;
    let m = &package.manifest;
    let named = m
        .release
        .as_deref()
        .map(|r| format!("{r}, "))
        .unwrap_or_default();
    rep.info(format!(
        "Using {what}: {named}package format {}, {} build steps",
        m.format,
        m.build.len()
    ));
    let release = m
        .release
        .clone()
        .unwrap_or_else(|| cat.root.release.clone());

    // Firmware a stopped run unpacked is used only when it's all there and
    // still the one the catalog names.
    let state = load_state(&dir);
    let extracted = state.extracted && !state.assembling && is_source(&working, src, rep);
    // The official firmware's download parts, only when they'll be unpacked.
    let mut parts = Vec::new();
    if !extracted && unpacked.is_none() {
        for p in &src.parts {
            parts.push(cache.get(p, rep)?);
        }
    }

    if !extracted {
        rep.stage("extract", "Unpacking the firmware");
        // Here and not in unpack_source, whose errors have the downloads
        // checked again.
        tools::app_still_there("stopped before unpacking the firmware")?;
        let tmp = working.with_extension("partial");
        // What a stopped run left makes room first: the space check counts
        // on it.
        for old in [&working, &tmp] {
            // Never the firmware the user chose, wherever it is.
            if unpacked.as_deref().is_some_and(|u| same_path(u, old)) {
                continue;
            }
            match fs::remove_file(old) {
                Err(e) if e.kind() != std::io::ErrorKind::NotFound => {
                    return Err(e).with_context(|| format!("removing {}", old.display()));
                }
                _ => {}
            }
        }
        if let Err(e) = unpack_source(src, unpacked.as_deref(), &parts, &tmp, rep) {
            // A download may have been damaged since it was checked: the
            // next try checks them all again and replaces what is bad. A
            // full drive says nothing against them.
            if unpacked.is_none() && !crate::fetch::drive_full(&e) {
                for a in &src.parts {
                    cache.recheck(a);
                }
            }
            return Err(e);
        }
        fs::rename(&tmp, &working)?;
        let state = State {
            extracted: true,
            assembling: false,
        };
        save_state(&dir, &state)?;
    } else {
        rep.info("Firmware already unpacked");
    }

    rep.stage("assemble", "Building Thimsy for your device");
    // Before the state says so: the next build can use the unpacked firmware.
    tools::app_still_there("stopped before the first build step")?;
    let state = State {
        extracted: true,
        assembling: true,
    };
    save_state(&dir, &state)?;
    for (i, op) in m.build.iter().enumerate() {
        rep.info(format!(
            "Step {}/{}: {}",
            i + 1,
            m.build.len(),
            describe(op)
        ));
        tools::app_still_there("stopped before the next build step")?;
        run_op(op, &working, &package, &opts.profile, &release, rep)
            .with_context(|| format!("build step {} ({})", i + 1, describe(op)))?;
    }

    rep.stage("validate", "Checking the result");
    let p = pac::Pac::open(&working)?;
    for op in &m.build {
        if let Op::LpWrite { entry, .. } | Op::LpGrow { entry, .. } = op {
            let e = p.find(entry)?;
            let mut f = File::open(&working)?;
            Super::new(&mut f, e.offset, e.size)
                .partitions()
                .context("super metadata after build")?;
        }
    }
    let bytes = fs::metadata(&working)?.len();
    let (sha, entries) = hash_image(&working, &mut |d, t| {
        rep.progress("Checksumming the image", d, t)
    })?;
    if sha != m.reference_sha256 {
        return Err(EngineError::new(
            Code::HashMismatch,
            format!(
                "the built image (sha256 {sha}) doesn't match the reference build its package names ({})",
                m.reference_sha256
            ),
        )
        .hint("Build again; report it if it persists.")
        .into());
    }
    rep.info("The image matches the reference build exactly");

    rep.stage("publish", "Finishing");
    // On the drive before anything says it's finished.
    OpenOptions::new()
        .write(true)
        .open(&working)
        .and_then(|f| f.sync_all())
        .with_context(|| format!("writing {}", working.display()))?;
    let rec = JobRecord {
        engine: crate::VERSION.into(),
        catalog: cat.root.version.clone(),
        device: d.id.clone(),
        profile: opts.profile.clone(),
        overrides: opts.overrides.clone(),
        image: final_path.clone(),
        bytes,
        sha256: sha,
        matches_reference: Some(true),
        reference_sha256: Some(m.reference_sha256.clone()),
        release: m.release.clone(),
        entries,
    };
    // Everything that still needs room or can be refused comes before the
    // image is replaced: a failure leaves the last build ready to install.
    // After that there are only two renames.
    let new_record = dir.join("job.json.new");
    util::write_atomic(&new_record, &serde_json::to_vec_pretty(&rec)?)?;
    // Partitions unpacked from an earlier image must never be flashed with
    // this one.
    let flash_dir = dir.join("flash");
    crate::flash::rescue_old_backups(&dir)?;
    if flash_dir.exists() {
        fs::remove_dir_all(&flash_dir)
            .with_context(|| format!("removing {}", flash_dir.display()))?;
    }
    save_state(&dir, &State::default())?;
    fs::rename(&working, &final_path)
        .with_context(|| format!("replacing {}", final_path.display()))?;
    fs::rename(&new_record, dir.join("job.json"))?;
    let _ = fs::remove_dir(&work);

    // The downloads this build used (the user's own files never go).
    if opts.delete_downloads {
        if unpacked.is_none() {
            for a in &src.parts {
                remove_download(&cache, a, rep);
            }
        }
        if downloaded {
            match cache.forget_package(pkg) {
                Ok(()) => rep.info(format!("Deleted {what} to save space")),
                Err(e) => rep.warn(format!("couldn't delete {what}: {e}")),
            }
        }
    }
    Ok(rec)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum From {
    Picked,
    Folder,
    Download,
}

/// The user's package of numbered parts is cut short: the part after the
/// last one is named, as it may be missing or still downloading.
fn name_next_part(mut e: anyhow::Error, paths: &[PathBuf]) -> anyhow::Error {
    if let (Some(next), Some(ee)) = (
        crate::fetch::next_part(paths),
        e.downcast_mut::<EngineError>(),
    ) {
        if ee.code == Code::BadPackage && ee.message.contains("cut short") {
            ee.message
                .push_str(&format!("; {next} may be missing or still downloading"));
        }
    }
    e
}

/// The package's files for messages: "X.tar (the file you chose)", "the
/// downloaded X.tar", "X.tar.001 and 2 more parts (in FOLDER)", and for
/// picked parts with others found next to them (not in `chosen`),
/// "X.tar.001 and 2 more parts (the file you chose and 2 parts next to it
/// in FOLDER)".
fn describe_package(paths: &[PathBuf], from: From, chosen: &[PathBuf]) -> String {
    let first = paths
        .first()
        .and_then(|p| p.file_name())
        .map(|n| n.to_string_lossy().to_string())
        .unwrap_or_default();
    let name = match paths.len() {
        0 | 1 => first,
        2 => format!("{first} and 1 more part"),
        n => format!("{first} and {} more parts", n - 1),
    };
    match from {
        From::Picked => {
            let found: Vec<&PathBuf> = paths.iter().filter(|p| !chosen.contains(p)).collect();
            match found.first() {
                None => format!("{name} (the file you chose)"),
                Some(f) => format!(
                    "{name} (the file you chose and {} next to it in {})",
                    match found.len() {
                        1 => "1 part".to_string(),
                        n => format!("{n} parts"),
                    },
                    f.parent().unwrap_or(Path::new("")).display()
                ),
            }
        }
        From::Folder => {
            let dir = paths
                .first()
                .and_then(|p| p.parent())
                .unwrap_or(Path::new(""));
            format!("{name} (in {})", dir.display())
        }
        From::Download => format!("the downloaded {name}"),
    }
}

/// Deletes `a` from the cache, if it's there. The build is finished by now:
/// one that can't be deleted is only told.
fn remove_download(cache: &Cache, a: &Artifact, rep: &Reporter) {
    match cache.forget(&a.file) {
        Ok(true) => rep.info(format!(
            "Deleted {} ({}) to save space",
            a.file,
            util::human_bytes(a.size)
        )),
        Ok(false) => {}
        Err(e) => rep.warn(format!("couldn't delete {}: {e}", a.file)),
    }
}

#[derive(Debug, Clone, Serialize)]
pub struct CleanItem {
    pub kind: &'static str, // downloads | image | backup | scratch
    pub path: PathBuf,
    pub bytes: u64,
    /// For one run's backups: its `device.json` (which device and partition
    /// table they came from, and when), when it has one.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub info: Option<serde_json::Value>,
}

fn dir_size(p: &Path) -> u64 {
    let Ok(meta) = fs::symlink_metadata(p) else {
        return 0;
    };
    if !meta.is_dir() {
        return meta.len();
    }
    fs::read_dir(p)
        .map(|rd| rd.flatten().map(|e| dir_size(&e.path())).sum())
        .unwrap_or(0)
}

/// Every file name the catalog can put in a cache.
fn known_files(cat: &Catalog) -> std::collections::HashSet<String> {
    let mut names = std::collections::HashSet::new();
    for d in &cat.devices {
        if let Some(src) = &d.source {
            names.extend(src.parts.iter().map(|a| a.file.clone()));
        }
        for pkg in d.packages.values() {
            names.insert(pkg.file.clone());
            names.extend(pkg.parts.iter().map(|p| p.file.clone()));
        }
        if let Some(img) = d.linux.as_ref().and_then(|l| l.image.as_ref()) {
            names.insert(img.file.clone());
            names.extend(img.parts.iter().map(|p| p.file.clone()));
        }
    }
    names
}

/// `name` without write_atomic's temporary suffix (`.tmp`, `.tmp.<pid>`
/// or `.tmp.<pid>-<n>`), or `name` itself.
fn strip_atomic_tmp(name: &str) -> &str {
    name.strip_suffix(".tmp")
        .or_else(|| crate::util::strip_pid_tmp(name))
        .unwrap_or(name)
}

/// What a cache entry called `name` is, if the engine put it there: a
/// download (`downloads`), a marker (`ok`, removed with its download) or
/// leftovers of an unfinished one (`scratch`). `None`: not ours, never
/// touched.
fn cache_kind(name: &str, known: &std::collections::HashSet<String>) -> Option<&'static str> {
    if known.contains(name) {
        return Some("downloads");
    }
    // write_atomic's temporary: `<name>.tmp.<pid>`, or `...-<n>` when
    // that name was taken; earlier engines wrote `<name>.tmp`.
    let base = strip_atomic_tmp(name);
    for (suffix, kind) in [
        (".partial.json", "scratch"),
        (".partial", "scratch"),
        (".import", "scratch"),
        (".ok", "ok"),
    ] {
        if let Some(stem) = base.strip_suffix(suffix) {
            if known.contains(stem) {
                return Some(if base != name { "scratch" } else { kind });
            }
        }
    }
    if base != name && known.contains(base) {
        return Some("scratch");
    }
    // Earlier engines named some scratch files `<stem>.import` / `.tmp`.
    let legacy = known.iter().any(|k| {
        let p = Path::new(k);
        p.with_extension("import").as_os_str() == name
            || p.with_extension("tmp").as_os_str() == name
    });
    legacy.then_some("scratch")
}

/// Whether an entry of a job's backup folder is one the engine made: a
/// run's folder, or a partition's image (the first engines had no run
/// folders). Anything else there is the user's.
fn is_backup(name: &str) -> bool {
    name.starts_with("run-") || name.contains(".img")
}

/// What `clean` could remove from a workspace: files in `cache/` the
/// catalog names (and their leftovers), and the folders of jobs named
/// `<device>-<profile>` for catalog devices and profiles. Nothing else in
/// the workspace is ever listed or removed.
pub fn cleanable(cat: &Catalog, workspace: &Path) -> Vec<CleanItem> {
    let mut items = Vec::new();
    let known = known_files(cat);
    let mut cache: Vec<PathBuf> = fs::read_dir(workspace.join("cache"))
        .into_iter()
        .flatten()
        .flatten()
        .map(|e| e.path())
        .collect();
    cache.sort();
    for p in cache {
        let name = p
            .file_name()
            .unwrap_or_default()
            .to_string_lossy()
            .to_string();
        let kind = match cache_kind(&name, &known) {
            Some("ok") | None => continue,
            Some(k) => k,
        };
        if fs::symlink_metadata(&p).is_ok_and(|m| m.is_dir()) {
            continue;
        }
        items.push(CleanItem {
            kind,
            bytes: dir_size(&p),
            path: p,
            info: None,
        });
    }
    let mut jobs = Vec::new();
    for d in &cat.devices {
        for p in &cat.profiles {
            let j = job_dir(workspace, &d.id, &p.id);
            if fs::symlink_metadata(&j).is_ok_and(|m| m.is_dir()) {
                jobs.push(j);
            }
        }
    }
    jobs.sort();
    for j in jobs {
        for (sub, kind) in [("work", "scratch"), ("flash", "scratch"), ("out", "image")] {
            let p = j.join(sub);
            if !p.exists() {
                continue;
            }
            let mut bytes = dir_size(&p);
            if sub == "flash" {
                bytes -= dir_size(&p.join("backup")).min(bytes);
            }
            if bytes > 0 {
                items.push(CleanItem {
                    kind,
                    path: p,
                    bytes,
                    info: None,
                });
            }
        }
        // Each run's backups on their own, so the app can keep some.
        let mut runs: Vec<PathBuf> = fs::read_dir(j.join("backup"))
            .into_iter()
            .flatten()
            .flatten()
            .filter(|e| is_backup(&e.file_name().to_string_lossy()))
            .map(|e| e.path())
            .collect();
        runs.sort();
        // Backups an earlier engine version left in the scratch folder:
        // never scratch (`clean --scratch` moves them to backup/).
        let legacy = j.join("flash").join("backup");
        if legacy.is_dir() {
            runs.push(legacy);
        }
        for p in runs {
            let bytes = dir_size(&p);
            if bytes == 0 {
                continue;
            }
            let info = fs::read(p.join(crate::flash::DEVICE_INFO))
                .ok()
                .and_then(|b| serde_json::from_slice(&b).ok());
            items.push(CleanItem {
                kind: "backup",
                path: p,
                bytes,
                info,
            });
        }
    }
    items
}

/// Lexically the same path (`.`/`..` and separators normalised).
fn same_path(a: &Path, b: &Path) -> bool {
    fn norm(p: &Path) -> PathBuf {
        let p = fs::canonicalize(p).unwrap_or_else(|_| p.to_path_buf());
        let mut out = PathBuf::new();
        for c in p.components() {
            match c {
                std::path::Component::CurDir => {}
                std::path::Component::ParentDir => {
                    out.pop();
                }
                c => out.push(c),
            }
        }
        out
    }
    norm(a) == norm(b)
}

/// Removes one item, with what belongs to it.
fn remove_item(it: &CleanItem) -> Result<()> {
    if it.kind == "scratch" && it.path.file_name().is_some_and(|n| n == "flash") {
        if let Some(job) = it.path.parent() {
            crate::flash::rescue_old_backups(job)?;
        }
    }
    if it.kind == "downloads" {
        // First: a file that then can't be removed isn't taken for checked.
        let marker = PathBuf::from(format!("{}.ok", it.path.display()));
        let _ = fs::remove_file(marker);
    }
    if fs::symlink_metadata(&it.path)?.is_dir() {
        fs::remove_dir_all(&it.path)?
    } else {
        fs::remove_file(&it.path)?
    }
    if it.kind == "scratch" {
        // A partial download goes with what's recorded about it.
        let side = PathBuf::from(format!("{}.json", it.path.display()));
        if it.path.extension().is_some_and(|x| x == "partial") {
            let _ = fs::remove_file(side);
        }
    }
    if it.kind == "image" {
        // The job can no longer be flashed.
        let _ = fs::remove_file(it.path.parent().unwrap().join("job.json"));
    }
    if it.kind == "backup" {
        if let Some(parent) = it.path.parent() {
            let _ = fs::remove_dir(parent); // only if now empty
        }
    }
    Ok(())
}

/// Which of `items` ([`cleanable`]'s) `clean` removes: those of `kinds`, and
/// those listed in `paths`. A path that isn't one of them is `bad_input`.
pub fn choose(
    mut items: Vec<CleanItem>,
    kinds: &[&str],
    paths: &[PathBuf],
) -> Result<Vec<CleanItem>> {
    for p in paths {
        if !items.iter().any(|it| same_path(&it.path, p)) {
            return Err(EngineError::new(
                Code::BadInput,
                format!(
                    "{} isn't something clean can remove (see clean --dry-run); nothing was removed",
                    p.display()
                ),
            )
            .into());
        }
    }
    items.retain(|it| kinds.contains(&it.kind) || paths.iter().any(|p| same_path(&it.path, p)));
    Ok(items)
}

/// Removes the chosen kinds, and the items listed in `paths` (each must be
/// an item [`cleanable`] lists; otherwise nothing is removed and the
/// command fails with `bad_input`). Returns bytes freed. An item that can't
/// be removed doesn't stop the others; the error then names it. Backups are
/// removed only when `backup` is asked for or their path is listed:
/// removing a job's scratch folder first moves any backup left in it to
/// the job's backup folder. Holds the workspace lock throughout.
pub fn clean(cat: &Catalog, workspace: &Path, kinds: &[&str], paths: &[PathBuf]) -> Result<u64> {
    // Nothing to clean (and no lock file to create) in a missing workspace.
    let _lock = if workspace.is_dir() || !paths.is_empty() {
        Some(lock_workspace(workspace)?)
    } else {
        None
    };
    let mut items = choose(cleanable(cat, workspace), kinds, paths)?;
    // Backups first: one left in the scratch folder is moved to the backup
    // folder when that goes, and would be missed here.
    items.sort_by_key(|it| it.kind != "backup");
    let mut freed = 0;
    let mut kept = Vec::new();
    for it in items {
        if fs::symlink_metadata(&it.path).is_err() {
            continue; // gone with another item
        }
        match remove_item(&it) {
            Ok(()) => freed += it.bytes,
            Err(e) => kept.push(format!("{} ({e:#})", it.path.display())),
        }
    }
    if !kept.is_empty() {
        bail!(
            "couldn't remove {}; {} of the rest was removed",
            kept.join(", "),
            util::human_bytes(freed)
        );
    }
    Ok(freed)
}

pub fn load_job(dir: &Path) -> Result<JobRecord> {
    let raw = fs::read(dir.join("job.json"))
        .with_context(|| format!("{} has no finished build", dir.display()))?;
    let mut rec: JobRecord = serde_json::from_slice(&raw)?;
    // The image is in the job's own folder, also when the workspace has been
    // moved or renamed since. (Flashing checks its sha256.)
    if let Some(name) = rec.image.file_name() {
        let here = dir.join("out").join(name);
        if here.is_file() {
            rec.image = here;
        }
    }
    Ok(rec)
}

fn describe(op: &Op) -> String {
    match op {
        Op::LpGrow { partition, .. } => format!("grow {partition}"),
        Op::LpWrite { partition, .. } => format!("write {partition}"),
        Op::LpDelta { partition, .. } => format!("patch {partition}"),
        Op::PacDelta { entry, .. } => format!("patch {entry}"),
        Op::PacSetInfo { .. } => "set product name".into(),
        Op::PacFixCrc => "update checksums".into(),
    }
}

/// Reader that hashes what passes through it.
struct HashingReader<R> {
    inner: R,
    hasher: Sha256,
    count: u64,
}
impl<R: Read> Read for HashingReader<R> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        let n = self.inner.read(buf)?;
        self.hasher.update(&buf[..n]);
        self.count += n as u64;
        Ok(n)
    }
}

/// A member's bytes, read whole (patches are small).
fn read_member(pkg: &Package, a: &package::Member) -> Result<Vec<u8>> {
    let mut v = Vec::new();
    archive::MultiVolume::open_spans(pkg.spans(a))?.read_to_end(&mut v)?;
    Ok(v)
}

/// The entry a `pac_delta` step patches, and its bytes: of the entries with
/// this ID or file name (IDs can repeat), the one the step was made from.
/// When none is, the first, which the patch then refuses.
fn delta_entry(p: &pac::Pac, name: &str, in_sha256: &str) -> Result<(pac::Entry, Vec<u8>)> {
    let mut first = None;
    for e in &p.entries {
        if e.size == 0 || (e.id != name && e.file != name) {
            continue;
        }
        let data = p.read_entry(e)?;
        if util::sha256_hex(&data) == in_sha256 {
            return Ok((e.clone(), data));
        }
        if first.is_none() {
            first = Some((e.clone(), data));
        }
    }
    first.with_context(|| format!("no entry {name:?} in {}", p.path.display()))
}

fn run_op(
    op: &Op,
    pac_path: &Path,
    pkg: &Package,
    profile: &str,
    release: &str,
    rep: &Reporter,
) -> Result<()> {
    let member = |id: &str| -> Result<&package::Member> {
        pkg.manifest
            .member(id)
            .with_context(|| format!("the package has no member {id}"))
    };
    match op {
        Op::LpGrow { entry, partition } => {
            let e = pac::Pac::open(pac_path)?.find(entry)?.clone();
            let mut f = OpenOptions::new().read(true).write(true).open(pac_path)?;
            let added = Super::new(&mut f, e.offset, e.size).grow(partition, None)?;
            rep.info(format!("{partition} grew by {}", util::human_bytes(added)));
        }
        Op::LpWrite {
            entry,
            partition,
            artifact,
        } => {
            let a = member(artifact)?;
            let e = pac::Pac::open(pac_path)?.find(entry)?.clone();
            let mut f = OpenOptions::new().read(true).write(true).open(pac_path)?;
            let mut sup = Super::new(&mut f, e.offset, e.size);
            let file = archive::MultiVolume::open_spans(pkg.spans(a))?;
            let (size, want, mut reader): (u64, String, HashingReader<Box<dyn Read>>) =
                match &a.unpack {
                    Some(u) if u.format == "zstd" => {
                        let dec = zstd::stream::read::Decoder::new(file)?;
                        (
                            u.size,
                            u.sha256.clone(),
                            HashingReader {
                                inner: Box::new(dec),
                                hasher: Sha256::new(),
                                count: 0,
                            },
                        )
                    }
                    Some(u) => bail!("unknown compression {}", u.format),
                    None => (
                        a.size,
                        a.sha256.clone(),
                        HashingReader {
                            inner: Box::new(file),
                            hasher: Sha256::new(),
                            count: 0,
                        },
                    ),
                };
            sup.replace(partition, &mut reader, size, &mut |d, t| {
                rep.progress_for("Writing {partition}", partition, d, t)
            })?;
            let got = hex::encode(reader.hasher.finalize());
            if reader.count != size || got != want {
                return Err(EngineError::new(
                    Code::HashMismatch,
                    format!("{} unpacked to sha256 {got}, expected {want}", a.file),
                )
                .into());
            }
        }
        Op::LpDelta {
            entry,
            partition,
            artifact,
            in_sha256,
            out_sha256,
        } => {
            let patch = read_member(pkg, member(artifact)?)?;
            let e = pac::Pac::open(pac_path)?.find(entry)?.clone();
            let mut f = OpenOptions::new().read(true).write(true).open(pac_path)?;
            let mut sup = Super::new(&mut f, e.offset, e.size);
            let cur = sup.read_partition(partition)?;
            let new = delta::apply(&cur, &patch, Some(in_sha256), Some(out_sha256), partition)?;
            sup.replace(partition, &mut &new[..], new.len() as u64, &mut |_, _| {})?;
        }
        Op::PacDelta {
            entry,
            artifact,
            in_sha256,
            out_sha256,
        } => {
            let patch = read_member(pkg, member(artifact)?)?;
            let p = pac::Pac::open(pac_path)?;
            let (e, cur) = delta_entry(&p, entry, in_sha256)?;
            let new = delta::apply(&cur, &patch, Some(in_sha256), Some(out_sha256), entry)?;
            pac::replace(pac_path, &e, &new)?;
        }
        Op::PacSetInfo { version, alias } => {
            let expand = |s: &str| {
                s.replace("{profile}", profile)
                    .replace("{release}", release)
            };
            pac::set_info(pac_path, &expand(version), &expand(alias))?;
        }
        Op::PacFixCrc => {
            let crc = pac::fix_crc(pac_path, &mut |d, t| {
                rep.progress("Updating checksums", d, t)
            })?;
            rep.info(format!("Data CRC {crc:04x}"));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::catalog::Container;
    use crate::events::MemorySink;
    use crate::testutil::{build_pac, pattern, E};

    /// Firmware of 100 bytes the catalog has as `kind`.
    fn source(kind: &str) -> Source {
        Source {
            id: "fw".into(),
            name: "Firmware".into(),
            kind: kind.into(),
            password: None,
            parts: Vec::new(),
            contains: "official.pac".into(),
            container: Container {
                format: "pac".into(),
                size: 100,
                sha256: "0".repeat(64),
            },
        }
    }

    /// The user's own unpacked firmware, on a drive that stops reading. A
    /// folder stands for it: Windows refuses to open it, the others to read
    /// it.
    #[test]
    fn an_unpacked_firmware_that_cannot_be_read_is_named() {
        let dir = tempfile::tempdir().unwrap();
        let from = dir.path().join("official.pac");
        std::fs::create_dir(&from).unwrap();
        let src = source("archive7z");
        let rep = Reporter::new(std::sync::Arc::new(MemorySink::default()));
        let tmp = dir.path().join("working.partial");
        let err = unpack_source(&src, Some(from.as_path()), &[], &tmp, &rep).unwrap_err();
        let msg = format!("{err:#}");
        assert!(msg.contains(&from.display().to_string()), "{msg}");
        assert!(!msg.contains("unexpected end of input"), "{msg}");
    }

    #[test]
    fn only_a_full_drive_is_told_as_one() {
        use std::io::ErrorKind;
        let told = |kind: ErrorKind| {
            let e = anyhow::Error::from(std::io::Error::from(kind)).context("writing fw.partial");
            told_if_full(e, Path::new("my-workspace"))
        };
        for kind in [ErrorKind::StorageFull, ErrorKind::QuotaExceeded] {
            let err = told(kind);
            let (code, hint) = crate::error::code_of(&err);
            assert_eq!(code, Code::NotEnoughSpace, "{err:#}");
            assert!(hint.unwrap().contains("more free space"));
            assert!(err.to_string().contains("my-workspace"), "{err}");
            assert!(err.to_string().contains("writing fw.partial"), "{err}");
        }
        let err = told(ErrorKind::PermissionDenied);
        assert_eq!(crate::error::code_of(&err).0, Code::Internal);
        assert_eq!(err.to_string(), "writing fw.partial");
    }

    /// Each way the firmware is unpacked, onto a drive with no room left.
    #[cfg(target_os = "linux")]
    #[test]
    fn a_drive_that_fills_up_while_unpacking_is_said_to_be_full() {
        let dir = tempfile::tempdir().unwrap();
        let data = pattern(100, 7);
        let plain = dir.path().join("official.pac");
        std::fs::write(&plain, &data).unwrap();
        let volumes = crate::testutil::build_7z(dir.path(), "fw", "official.pac", &data, "pw", 2);
        let archive = Source {
            password: Some("pw".into()),
            ..source("archive7z")
        };
        let rep = Reporter::new(std::sync::Arc::new(MemorySink::default()));
        let full = Path::new("/dev/full");
        for (what, src, unpacked, parts) in [
            ("archive", &archive, None, volumes),
            ("own copy", &archive, Some(plain.as_path()), Vec::new()),
            ("file", &source("file"), None, vec![plain.clone()]),
        ] {
            let err = unpack_source(src, unpacked, &parts, full, &rep).unwrap_err();
            let err = told_if_full(err, dir.path());
            let code = crate::error::code_of(&err).0;
            assert_eq!(code, Code::NotEnoughSpace, "{what}: {err:#}");
            assert!(err.to_string().contains("/dev/full"), "{what}: {err}");
        }
        assert_eq!(std::fs::read(&plain).unwrap(), data);
    }

    #[test]
    fn a_patch_goes_to_the_entry_it_was_made_from() {
        let (one, two) = (pattern(4096, 1), pattern(4096, 2));
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("x.pac");
        let entries = [
            E("UBOOTLoader", "u-boot.bin", one.clone()),
            E("BOOT", "boot.img", pattern(4096, 3)),
            E("UBOOTLoader", "u-boot.bin", two.clone()),
        ];
        std::fs::write(&path, build_pac(&entries, "v", "a")).unwrap();
        let p = pac::Pac::open(&path).unwrap();
        let find = |name: &str, data: &[u8]| {
            let (e, got) = delta_entry(&p, name, &util::sha256_hex(data)).unwrap();
            (e.index, got)
        };
        assert_eq!(find("UBOOTLoader", &one), (0, one.clone()));
        assert_eq!(find("UBOOTLoader", &two), (2, two.clone()));
        // By its file name too.
        assert_eq!(find("u-boot.bin", &two), (2, two.clone()));
        // Made from none of them: the first, for the patch to refuse.
        assert_eq!(find("UBOOTLoader", b"other"), (0, one.clone()));
        assert!(delta_entry(&p, "Nope", &util::sha256_hex(&one)).is_err());
    }

    #[test]
    fn cache_kind_knows_write_atomics_temporary() {
        let known: std::collections::HashSet<String> =
            ["fw.7z.002".to_string()].into_iter().collect();
        for name in [
            "fw.7z.002.ok.tmp",
            "fw.7z.002.ok.tmp.1234",
            "fw.7z.002.ok.tmp.1234-2",
            "fw.7z.002.partial.json.tmp.999",
            "fw.7z.002.tmp.1234",
        ] {
            assert_eq!(cache_kind(name, &known), Some("scratch"), "{name}");
        }
        assert_eq!(cache_kind("fw.7z.002.ok", &known), Some("ok"));
        for name in [
            "holiday.tmp.1234",
            "fw.7z.002.ok.tmp.abc",
            "fw.7z.002.ok.tmp.1234-x",
            "fw.7z.002.ok.tmp.",
        ] {
            assert_eq!(cache_kind(name, &known), None, "{name}");
        }
    }

    #[test]
    fn finds_the_bundled_build_next_to_the_engine_the_app_or_the_mac_app() {
        let dirs = build_dirs_near(Path::new(
            "/Applications/Thimsy Installer.app/Contents/MacOS/engine/thimsy-installer",
        ));
        assert!(
            dirs.contains(&PathBuf::from("/Applications/thimsy-build")),
            "{dirs:?}"
        );
        assert_eq!(
            dirs[0],
            PathBuf::from("/Applications/Thimsy Installer.app/Contents/MacOS/engine/thimsy-build")
        );
        // Windows/Linux layout: next to the engine or one level up only.
        let dirs = build_dirs_near(Path::new("/opt/thimsy/engine/thimsy-installer"));
        assert_eq!(
            dirs,
            [
                PathBuf::from("/opt/thimsy/engine/thimsy-build"),
                PathBuf::from("/opt/thimsy/engine/../thimsy-build"),
            ]
        );
    }
}
