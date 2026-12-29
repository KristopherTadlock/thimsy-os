//! Downloads with resume and sha256 checks, local imports, the cache, and
//! finding the Thimsy package among the user's files.

use crate::catalog::{Artifact, Package, Source};
use crate::error::{Code, EngineError};
use crate::events::Reporter;
use crate::{tools, util};
use anyhow::{Context, Result};
use serde::{Deserialize, Serialize};
use std::cell::Cell;
use std::collections::{BTreeMap, BTreeSet};
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;

/// Where verified files live: `<workspace>/cache/<file>`, with a
/// `<file>.ok` marker recording the hash it was verified against (or, for
/// a downloaded package, that its download finished and which file of the
/// server's it is).
/// `imports` are folders to look in, or files the user picked.
pub struct Cache {
    pub dir: PathBuf,
    pub imports: Vec<PathBuf>,
    /// Longest wait for the server's answer or for the next piece of a
    /// download before the attempt counts as stalled (and is resumed).
    pub read_timeout: Duration,
    /// Pause before retrying a download that made no progress (times the
    /// attempt number).
    pub retry_delay: Duration,
    /// Whether a server answered a download already: the connection worked
    /// in this run.
    connected: Cell<bool>,
}

/// The files called `name` of `size` bytes among `imports`: picked directly,
/// or inside an import folder.
fn matches_in<'a>(
    imports: &'a [PathBuf],
    name: &'a str,
    size: u64,
) -> impl Iterator<Item = PathBuf> + 'a {
    imports.iter().filter_map(move |imp| {
        let cand = if imp.is_dir() {
            imp.join(name)
        } else if imp.file_name().is_some_and(|n| n == name) {
            imp.clone()
        } else {
            return None;
        };
        fs::metadata(&cand)
            .is_ok_and(|m| m.is_file() && m.len() == size)
            .then_some(cand)
    })
}

/// The first file called `name` of `size` bytes among `imports`.
pub fn find_in(imports: &[PathBuf], name: &str, size: u64) -> Option<PathBuf> {
    matches_in(imports, name, size).next()
}

/// Files the user picked (not folders), in the order given.
pub fn picked_files(imports: &[PathBuf]) -> Vec<&PathBuf> {
    imports.iter().filter(|p| p.is_file()).collect()
}

fn file_len(p: &Path) -> Option<u64> {
    fs::metadata(p)
        .ok()
        .filter(|m| m.is_file())
        .map(|m| m.len())
}

/// The unpacked file `name` of `size` bytes: by name in an import folder or
/// among the picked files, or a picked file of exactly that size under any
/// name (checked by sha256 once used).
pub fn find_unpacked(imports: &[PathBuf], name: &str, size: u64) -> Option<PathBuf> {
    find_in(imports, name, size).or_else(|| {
        picked_files(imports)
            .into_iter()
            .find(|p| file_len(p) == Some(size))
            .cloned()
    })
}

/// Whether a picked file is the official firmware or one of its download
/// parts (by name, or by size under any name), rather than a Thimsy package.
pub fn is_source_file(src: Option<&Source>, p: &Path) -> bool {
    let Some(src) = src else {
        return false;
    };
    let name = p.file_name().map(|n| n.to_string_lossy().to_string());
    let len = file_len(p);
    name.as_deref() == Some(src.contains.as_str())
        || len == Some(src.container.size)
        || src
            .parts
            .iter()
            .any(|a| name.as_deref() == Some(a.file.as_str()) || len == Some(a.size))
}

/// Whether a file is the official firmware or one of its download parts by
/// name alone (see [`is_source_file`], which also goes by size).
fn is_source_name(src: Option<&Source>, p: &Path) -> bool {
    let Some(src) = src else {
        return false;
    };
    let name = file_name(p);
    name == src.contains || src.parts.iter().any(|a| name == a.file)
}

/// N of a `name.NNN` part (parts count from 001).
fn part_number(p: &Path) -> Option<u32> {
    let ext = p.extension()?.to_str()?;
    (ext.len() >= 3 && ext.bytes().all(|b| b.is_ascii_digit()))
        .then(|| ext.parse().ok())
        .flatten()
        .filter(|&n| n > 0)
}

/// A file's name without its `.NNN` part number (`x.tar` for `x.tar.001`).
fn part_stem(p: &Path) -> String {
    p.file_stem()
        .unwrap_or_default()
        .to_string_lossy()
        .to_string()
}

fn file_name(p: &Path) -> String {
    p.file_name()
        .unwrap_or_default()
        .to_string_lossy()
        .to_string()
}

/// The name of the part after the last of `parts` (`x.tar.004` after
/// `x.tar.003`) when they're all numbered parts: the one to name when they
/// turn out to be cut short.
pub fn next_part(parts: &[PathBuf]) -> Option<String> {
    let last = parts.last()?;
    if !parts.iter().all(|p| part_number(p).is_some()) {
        return None;
    }
    let n = part_number(last)? + 1;
    let width = last.extension().map_or(3, |e| e.len());
    Some(format!("{}.{n:0width$}", part_stem(last)))
}

/// How many missing part names an error lists before "and N more".
const MISSING_LISTED: usize = 5;

/// The parts of `stem` missing below the highest of `parts`: the first few
/// names and how many more, or `None` when none is.
fn missing_parts(stem: &str, parts: &BTreeMap<u32, PathBuf>) -> Option<String> {
    let last = *parts.keys().next_back()?;
    let gaps = last as usize - parts.len();
    if gaps == 0 {
        return None;
    }
    let names: Vec<String> = (1..last)
        .filter(|n| !parts.contains_key(n))
        .take(MISSING_LISTED)
        .map(|n| format!("{stem}.{n:03}"))
        .collect();
    let more = match gaps.saturating_sub(names.len()) {
        0 => String::new(),
        n => format!(" and {n} more"),
    };
    Some(format!("{}{more}", names.join(", ")))
}

/// The Thimsy package among the picked files: every picked file that isn't
/// the official firmware (see [`is_source_file`]; a numbered part with the
/// name of a picked package part is the firmware only by its name). One
/// file without a part number is the package, under any name; several such
/// files are its parts in the order given. When the picked files are all
/// numbered parts (`name.001`, `name.002`, ...), they're put in number
/// order, and the parts after the highest one, of its name in the picked
/// parts' folders, are added while the next number is there: picking only
/// the first part (as for a split 7-Zip archive), or the first few, finds
/// the rest next to them. Parts missing below the highest one picked are
/// looked for next to the picked ones too; the picked ones must then have
/// one name, and parts still missing fail with `bad_input` naming them.
/// Empty when no picked file is a package. Whether it really is one (and
/// isn't cut short) is for [`crate::package`] to say.
pub fn picked_package(src: Option<&Source>, imports: &[PathBuf]) -> Result<Vec<PathBuf>> {
    let picked = picked_files(imports);
    // Names of picked parts that are surely package parts: other parts of
    // those names are the firmware only by name, whatever their size.
    let package_stems: BTreeSet<String> = picked
        .iter()
        .filter(|p| part_number(p).is_some() && !is_source_file(src, p))
        .map(|p| part_stem(p))
        .collect();
    let is_firmware = |p: &Path| {
        if part_number(p).is_some() && package_stems.contains(&part_stem(p)) {
            is_source_name(src, p)
        } else {
            is_source_file(src, p)
        }
    };
    let files: Vec<PathBuf> = picked
        .into_iter()
        .filter(|p| !is_firmware(p))
        .cloned()
        .collect();
    let Some(nums) = files
        .iter()
        .map(|p| part_number(p))
        .collect::<Option<Vec<u32>>>()
        .filter(|n| !n.is_empty())
    else {
        return Ok(files);
    };
    let bad = |what: String| -> EngineError {
        let names: Vec<String> = files.iter().map(|p| file_name(p)).collect();
        EngineError::new(
            Code::BadInput,
            format!(
                "the files you chose ({}) look like parts of a Thimsy package, but {what}",
                names.join(", ")
            ),
        )
    };
    let mut parts: BTreeMap<u32, PathBuf> = Default::default();
    for (n, p) in nums.into_iter().zip(&files) {
        match parts.get(&n) {
            Some(q) if q != p => {
                return Err(bad("two of them have the same part number".into())
                    .hint("Choose every part of the Thimsy package together, then try again.")
                    .into())
            }
            _ => {
                parts.insert(n, p.clone());
            }
        }
    }
    // The parts of a name in the picked parts' folders, by number.
    let dirs: BTreeSet<PathBuf> = files
        .iter()
        .map(|p| match p.parent() {
            Some(d) if !d.as_os_str().is_empty() => d.to_path_buf(),
            _ => PathBuf::from("."),
        })
        .collect();
    let next_to = |stem: &str| {
        let mut found = BTreeMap::new();
        for dir in &dirs {
            for e in fs::read_dir(dir).into_iter().flatten().flatten() {
                let path = e.path();
                let Some(n) = part_number(&path) else {
                    continue;
                };
                if part_stem(&path) == stem && path.is_file() && !is_source_name(src, &path) {
                    found.entry(n).or_insert(path);
                }
            }
        }
        found
    };
    let last = parts.keys().next_back().copied().unwrap_or(0);
    // Parts missing below the highest one picked: found next to the picked
    // ones, or named.
    if parts.len() < last as usize {
        let stem = part_stem(&files[0]);
        if let Some(other) = files.iter().find(|p| part_stem(p) != stem) {
            return Err(bad(format!(
                "{} and {} are parts of different files",
                file_name(&files[0]),
                file_name(other)
            ))
            .hint("Choose every part of the Thimsy package together, then try again.")
            .into());
        }
        for (n, p) in next_to(&stem) {
            if n < last {
                parts.entry(n).or_insert(p);
            }
        }
        if let Some(missing) = missing_parts(&stem, &parts) {
            let what = format!("not all of them are there; missing: {missing}");
            let err = bad(what).hint(
                "Put every part of the Thimsy package in the same folder, then choose them again.",
            );
            return Err(err.into());
        }
    }
    // The parts after the highest one picked, while the next one is there.
    // Anything past a gap isn't used: a package missing a part is cut short,
    // and the missing part is named then (see [`next_part`]).
    let found = next_to(&part_stem(&parts[&last]));
    for n in last.saturating_add(1)..=u32::MAX {
        let Some(p) = found.get(&n) else { break };
        parts.insert(n, p.clone());
    }
    Ok(parts.into_values().collect())
}

/// Whether `name` is a package for `device` and `profile` as Thimsy names
/// them (`Thimsy-<release>-<device>-<profile>.tar`), or the catalog's name.
fn package_name(name: &str, device: &str, profile: &str, pkg: Option<&Package>) -> bool {
    pkg.is_some_and(|p| p.file == name)
        || (name.starts_with("Thimsy-") && name.ends_with(&format!("-{device}-{profile}.tar")))
}

/// A package for `device` and `profile` in one of `folders` (import folders,
/// then the `thimsy-build` folder next to the app), by name: the `.tar`, or
/// its `.tar.001`, `.tar.002`, ... parts. The first folder that has one
/// wins; a folder with two different ones is an error (`bad_input`). So are
/// parts with others missing before them, unless another folder has a
/// package.
pub fn package_in_folders(
    folders: &[PathBuf],
    device: &str,
    profile: &str,
    pkg: Option<&Package>,
) -> Result<Option<Vec<PathBuf>>> {
    let mut cut = None;
    for dir in folders.iter().filter(|d| d.is_dir()) {
        let mut wholes: Vec<PathBuf> = Vec::new();
        let mut parts: BTreeMap<String, BTreeMap<u32, PathBuf>> = Default::default();
        for e in fs::read_dir(dir).into_iter().flatten().flatten() {
            let path = e.path();
            if !path.is_file() {
                continue;
            }
            let name = e.file_name().to_string_lossy().to_string();
            if package_name(&name, device, profile, pkg) {
                wholes.push(path);
            } else if let Some(n) = part_number(&path) {
                let stem = path
                    .file_stem()
                    .unwrap_or_default()
                    .to_string_lossy()
                    .to_string();
                if package_name(&stem, device, profile, pkg) {
                    parts.entry(stem).or_default().insert(n, path);
                }
            }
        }
        let mut found: Vec<Vec<PathBuf>> = wholes.iter().map(|p| vec![p.clone()]).collect();
        let mut incomplete = None;
        for (stem, ps) in parts {
            if wholes
                .iter()
                .any(|w| w.file_name().is_some_and(|n| n.to_string_lossy() == stem))
            {
                continue;
            }
            incomplete = incomplete.or(missing_parts(&stem, &ps));
            found.push(ps.into_values().collect());
        }
        match found.len() {
            0 => continue,
            1 => match incomplete {
                None => return Ok(found.pop()),
                Some(missing) => cut = cut.or(Some((dir, missing))),
            },
            _ => {
                found.sort();
                let names: Vec<String> = found
                    .iter()
                    .map(|f| {
                        f[0].file_name()
                            .unwrap_or_default()
                            .to_string_lossy()
                            .to_string()
                    })
                    .collect();
                return Err(EngineError::new(
                    Code::BadInput,
                    format!(
                        "{} holds more than one Thimsy package for {device} ({profile}): {}",
                        dir.display(),
                        names.join(", ")
                    ),
                )
                .hint("There is more than one Thimsy package in that folder. Choose the one to use with Use a file I already downloaded.")
                .into());
            }
        }
    }
    let Some((dir, missing)) = cut else {
        return Ok(None);
    };
    Err(EngineError::new(
        Code::BadInput,
        format!(
            "{} holds only some parts of a Thimsy package; missing: {missing}",
            dir.display()
        ),
    )
    .hint("Put every part of the Thimsy package in the same folder, then choose them again.")
    .into())
}

/// The files the package `pkg` is downloaded as, itself or its parts, each
/// with its addresses.
fn package_pieces(pkg: &Package) -> Vec<(&str, &[String])> {
    if pkg.parts.is_empty() {
        vec![(pkg.file.as_str(), pkg.urls.as_slice())]
    } else {
        pkg.parts
            .iter()
            .map(|p| (p.file.as_str(), p.urls.as_slice()))
            .collect()
    }
}

/// The names of the files the package `pkg` is downloaded as.
pub(crate) fn package_files(pkg: &Package) -> Vec<&str> {
    package_pieces(pkg).into_iter().map(|(f, _)| f).collect()
}

/// What is known of the package file `file` in `cache_dir`, if its download
/// finished: which file of the server's it is, or nothing about that (an
/// empty record) when an earlier engine downloaded it.
fn download_record(cache_dir: &Path, file: &str) -> Option<PartialInfo> {
    let marker = fs::read_to_string(cache_dir.join(format!("{file}.ok"))).ok()?;
    let (done, record) = marker.split_once('\n').unwrap_or((marker.as_str(), ""));
    let here = done.trim() == DOWNLOADED && cache_dir.join(file).is_file();
    here.then(|| serde_json::from_str(record).unwrap_or_default())
}

/// The package file `file` in `cache_dir`, if its download finished.
pub(crate) fn downloaded(cache_dir: &Path, file: &str) -> Option<PathBuf> {
    download_record(cache_dir, file).map(|_| cache_dir.join(file))
}

/// The package `pkg` (or each of its parts) as an earlier run downloaded
/// it into `cache_dir`, if that download finished.
pub fn cached_package(cache_dir: &Path, pkg: &Package) -> Option<Vec<PathBuf>> {
    package_files(pkg)
        .into_iter()
        .map(|f| downloaded(cache_dir, f))
        .collect()
}

/// What a download must be: its name, where it is, and its size and sha256
/// when they're known in advance (a Thimsy package's aren't: its manifest
/// is checked once it's here).
struct Fetch {
    file: String,
    size: Option<u64>,
    /// The most it may be when `size` isn't known.
    max: u64,
    sha256: Option<String>,
    urls: Vec<String>,
    note: Option<String>,
}

/// The most a package file (or one part) may be, given the catalog's
/// estimate of the whole package: ample for one that has grown, and an end
/// to a download that has none.
fn package_max(approx_size: u64) -> u64 {
    approx_size.saturating_mul(2).saturating_add(16 << 20)
}

/// What a finished package download's marker starts with. The next line, when
/// there is one, is its [`PartialInfo`].
const DOWNLOADED: &str = "downloaded";

/// The longest wait for the server to say which package it has. Without a
/// connection the package that is here is used, and nobody should wait long
/// for that.
const ASK_TIMEOUT: Duration = Duration::from_secs(8);

/// How many attempts in a row may get nothing new before a download that
/// got nothing yet is given up.
const TRIES: u32 = 3;

/// The same once it got something, or when no server answers any more in a
/// run where one did (between two files): the connection worked, so it's
/// given about a minute to come back (a laptop that woke up, a router that
/// starts again).
const TRIES_UNDER_WAY: u32 = 8;

/// What `<file>.partial.json` records about a download in progress, so a
/// resume only ever continues the same file from the same server. A finished
/// package keeps it in its marker, to be compared with what the server has
/// later.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
struct PartialInfo {
    url: String,
    sha256: String,
    size: u64,
    etag: Option<String>,
    last_modified: Option<String>,
}

/// Whether the server's file is the package that was downloaded.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum OnServer {
    /// It is, as far as can be told.
    Same,
    /// It's another one, of this many bytes.
    Newer(u64),
    /// The server didn't say (no connection, or the file isn't public).
    Unknown,
}

/// Whether the server's file `now` is another one than the finished download
/// `known`, which is `len` bytes long. One of the same size counts as the
/// same unless what the server calls it (its `ETag`, its date) has changed
/// altogether: a file only moved to another store may get a new `ETag`.
fn differs(len: u64, known: &PartialInfo, now: &PartialInfo) -> bool {
    if len != now.size {
        return true;
    }
    if known.url != now.url {
        return false;
    }
    let same = |a: &Option<String>, b: &Option<String>| Some(a.as_ref()? == b.as_ref()?);
    let told = [
        same(&known.etag, &now.etag),
        same(&known.last_modified, &now.last_modified),
    ];
    told.contains(&Some(false)) && !told.contains(&Some(true))
}

impl Cache {
    pub fn new(dir: PathBuf, imports: Vec<PathBuf>) -> Result<Self> {
        fs::create_dir_all(&dir).with_context(|| format!("creating {}", dir.display()))?;
        Ok(Cache {
            dir,
            imports,
            read_timeout: Duration::from_secs(60),
            retry_delay: Duration::from_secs(2),
            connected: Cell::new(false),
        })
    }

    fn marker_for(&self, file: &str) -> PathBuf {
        self.dir.join(format!("{file}.ok"))
    }

    fn is_verified(&self, a: &Artifact, path: &Path) -> bool {
        let Ok(meta) = fs::metadata(path) else {
            return false;
        };
        if meta.len() != a.size {
            return false;
        }
        fs::read_to_string(self.marker_for(&a.file)).is_ok_and(|m| m.trim() == a.sha256)
    }

    /// Checks the file at `path`, called `name` in messages, against `a`'s
    /// sha256.
    fn verify(&self, a: &Artifact, path: &Path, name: &str, rep: &Reporter) -> Result<()> {
        let got = util::sha256_file(path, |d, t| {
            rep.progress_for("Checking {file}", &a.file, d, t)
        })?;
        if got != a.sha256 {
            return Err(EngineError::new(
                Code::HashMismatch,
                format!("{name} has sha256 {got}, expected {}", a.sha256),
            )
            .hint("The file is damaged or a different version. Delete it and download again.")
            .into());
        }
        Ok(())
    }

    /// Records that the cache's own copy of `a` was checked. Only once the
    /// checked file has its final name: were it marked before, a move that
    /// fails would leave an older file there marked as checked.
    fn mark(&self, a: &Artifact) -> Result<()> {
        util::write_atomic(&self.marker_for(&a.file), a.sha256.as_bytes())
    }

    /// Forgets that `a` was checked: the next [`Cache::get`] hashes the
    /// file again, and replaces it when it's damaged.
    pub fn recheck(&self, a: &Artifact) {
        let _ = fs::remove_file(self.marker_for(&a.file));
    }

    /// Returns the path of a verified copy of `a`, fetching it if needed.
    pub fn get(&self, a: &Artifact, rep: &Reporter) -> Result<PathBuf> {
        tools::app_still_there(DOWNLOAD_STOPS)?;
        let dest = self.dir.join(&a.file);
        if self.is_verified(a, &dest) {
            rep.info(format!("{} already downloaded", a.file));
            return Ok(dest);
        }
        // Here, but not known to be good (copied in by hand, or to be
        // checked again).
        if file_len(&dest) == Some(a.size) {
            if self.verify(a, &dest, &a.file, rep).is_ok() {
                self.mark(a)?;
                return Ok(dest);
            }
            fs::remove_file(&dest)?;
        }
        // A file the user picked, or one in a folder of downloads: the first
        // good one.
        let tmp = self.dir.join(format!("{}.import", a.file));
        let mut damaged = None;
        for cand in matches_in(&self.imports, &a.file, a.size) {
            rep.info(format!("Importing {} from {}", a.file, cand.display()));
            copy_with_progress(&cand, &tmp, &a.file, Some(a.size), rep)?;
            match self.verify(a, &tmp, &cand.display().to_string(), rep) {
                Ok(()) => {
                    fs::rename(&tmp, &dest)?;
                    self.mark(a)?;
                    return Ok(dest);
                }
                Err(e) => {
                    let _ = fs::remove_file(&tmp);
                    damaged = damaged.or(Some(e));
                }
            }
        }
        if let Some(e) = damaged {
            return Err(e);
        }
        let f = Fetch {
            file: a.file.clone(),
            size: Some(a.size),
            max: a.size,
            sha256: Some(a.sha256.clone()),
            urls: a.urls.clone(),
            note: a.note.clone(),
        };
        let (dest, _) = self.fetch(&f, rep, &|p| self.verify(a, p, &a.file, rep))?;
        self.mark(a)?;
        Ok(dest)
    }

    /// Downloads the package `pkg` (or each of its parts) into the cache.
    /// Its size and contents aren't known in advance: the caller opens it
    /// and checks it against its own manifest. Parts an earlier run finished
    /// are kept unless the server has others by now: the missing ones come
    /// from there, and parts of two releases don't make a package.
    pub fn download_package(&self, pkg: &Package, rep: &Reporter) -> Result<Vec<PathBuf>> {
        let pieces = package_pieces(pkg);
        let mut out = Vec::new();
        for (file, urls) in &pieces {
            if let Some(known) = download_record(&self.dir, file) {
                let dest = self.dir.join(file);
                let len = file_len(&dest).unwrap_or(0);
                let now = match pieces.len() {
                    1 => None,
                    _ => self.ask_server(urls, &known, pkg).ok(),
                };
                if now.is_none_or(|now| !differs(len, &known, &now)) {
                    rep.info(format!("{file} already downloaded"));
                    out.push(dest);
                    continue;
                }
                rep.info(format!(
                    "{file} is from another release than the server has now; downloading it again"
                ));
            }
            let _ = fs::remove_file(self.marker_for(file));
            out.push(self.download_piece(pkg, file, urls, rep, &|_| Ok(()))?);
        }
        Ok(out)
    }

    /// Downloads the package `pkg` although one is here. That one stays until
    /// the new one is complete and `check` accepts it: a download that fails,
    /// or a package this installer can't use, takes nothing away. (One for a
    /// newer installer stays beside it, as a finished `.partial`.) One in parts
    /// goes first, so that parts of two releases never lie here as one package.
    pub fn replace_package(
        &self,
        pkg: &Package,
        rep: &Reporter,
        check: &dyn Fn(&Path) -> Result<()>,
    ) -> Result<Vec<PathBuf>> {
        if pkg.parts.is_empty() {
            let path = self.download_piece(pkg, &pkg.file, &pkg.urls, rep, check)?;
            return Ok(vec![path]);
        }
        self.forget_package(pkg)
            .context("removing the package that is replaced")?;
        self.download_package(pkg, rep)
    }

    /// Downloads one file of the package `pkg`, once `check` accepts it, and
    /// records which file of the server's it is.
    fn download_piece(
        &self,
        pkg: &Package,
        file: &str,
        urls: &[String],
        rep: &Reporter,
        check: &dyn Fn(&Path) -> Result<()>,
    ) -> Result<PathBuf> {
        // All of it may be here from a try that ended because it needs a
        // newer installer. It's used unless the server has another by now:
        // that one may be for this installer.
        let partial = self.dir.join(format!("{file}.partial"));
        let known = read_sidecar(&partial);
        let complete = known.size > 0 && file_len(&partial) == Some(known.size);
        let another = |now: PartialInfo| differs(known.size, &known, &now);
        if complete && self.ask_server(urls, &known, pkg).is_ok_and(another) {
            rep.info(format!(
                "{file} is from another release than the server has now; downloading it again"
            ));
            discard(&partial);
        }
        let f = Fetch {
            file: file.to_string(),
            size: None,
            max: package_max(pkg.approx_size),
            sha256: None,
            urls: urls.to_vec(),
            note: pkg.note.clone(),
        };
        let (path, info) = self.fetch(&f, rep, check)?;
        let record = serde_json::to_string(&info)?;
        let marker = format!("{DOWNLOADED}\n{record}\n");
        util::write_atomic(&self.marker_for(file), marker.as_bytes())?;
        Ok(path)
    }

    /// Whether the server has another package than `pkg` as it is here, from
    /// its answers' headers alone: nothing is downloaded. Not finding out is
    /// no error, and ends the asking.
    pub fn compare_with_server(&self, pkg: &Package, rep: &Reporter) -> OnServer {
        let mut newer = false;
        let mut size = 0;
        for (file, urls) in package_pieces(pkg) {
            let Some(known) = download_record(&self.dir, file) else {
                return OnServer::Unknown;
            };
            let now = match self.ask_server(urls, &known, pkg) {
                Ok(now) => now,
                Err(e) => {
                    rep.info(format!(
                        "couldn't find out whether there is a newer {file}: {e:#}"
                    ));
                    return OnServer::Unknown;
                }
            };
            let len = file_len(&self.dir.join(file)).unwrap_or(0);
            newer |= differs(len, &known, &now);
            size += now.size;
        }
        if newer {
            OnServer::Newer(size)
        } else {
            OnServer::Same
        }
    }

    /// What the server has now for a file of the package `pkg`, without
    /// downloading it: asked once, at the address the finished download
    /// `known` came from, else at the first of `urls`.
    fn ask_server(
        &self,
        urls: &[String],
        known: &PartialInfo,
        pkg: &Package,
    ) -> Result<PartialInfo> {
        let url = urls
            .iter()
            .find(|u| **u == known.url)
            .or(urls.first())
            .context("it has no download address")?;
        let mut now = PartialInfo {
            url: url.clone(),
            ..Default::default()
        };
        if let Some(local) = url.strip_prefix("file://") {
            now.size = fs::metadata(local)?.len();
            return Ok(now);
        }
        let agent: ureq::Agent = ureq::Agent::config_builder()
            .timeout_global(Some(self.read_timeout.min(ASK_TIMEOUT)))
            .http_status_as_error(false)
            .user_agent(format!("thimsy-installer/{}", crate::VERSION))
            .build()
            .into();
        // One byte, asked for as a download is: an address signed for
        // downloading may refuse a HEAD request. A server that sends the
        // whole file instead isn't read further than its headers.
        let resp = agent
            .get(url)
            .header("Accept-Encoding", "identity")
            .header("Range", "bytes=0-0")
            .call()
            .with_context(|| format!("connecting to {url}"))?;
        let header = |name: &str| {
            resp.headers()
                .get(name)
                .and_then(|v| v.to_str().ok())
                .map(str::to_string)
        };
        let size = match resp.status().as_u16() {
            206 => header("content-range")
                .and_then(|v| content_range_start(&v))
                .and_then(|(_, total)| total),
            200 => header("content-length").and_then(|v| v.trim().parse().ok()),
            404 | 410 => return Err(NotPublished.into()),
            status => anyhow::bail!("server answered HTTP {status}"),
        };
        // A login page of a hotel's network, say, is no package.
        if header("content-type").is_some_and(|t| t.starts_with("text/html")) {
            anyhow::bail!("the server answered with a web page");
        }
        now.size = size
            .filter(|&n| n > 0 && n <= package_max(pkg.approx_size))
            .context("the server didn't say a size a package can have")?;
        now.etag = header("etag");
        now.last_modified = header("last-modified");
        Ok(now)
    }

    /// Removes the finished download `file` from the cache, and says whether
    /// it was there. Its marker goes first: a file that then can't be removed
    /// is at least not taken for a checked one.
    pub fn forget(&self, file: &str) -> std::io::Result<bool> {
        let removed = |r: std::io::Result<()>| match r {
            Ok(()) => Ok(true),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(false),
            Err(e) => Err(e),
        };
        removed(fs::remove_file(self.marker_for(file)))?;
        removed(fs::remove_file(self.dir.join(file)))
    }

    /// Removes a downloaded package (or its parts) from the cache, so the
    /// next try downloads it again. Goes on after a file that can't be
    /// removed, and returns the last such error.
    pub fn forget_package(&self, pkg: &Package) -> std::io::Result<()> {
        let mut result = Ok(());
        let parts = pkg.parts.iter().map(|p| p.file.as_str());
        for f in std::iter::once(pkg.file.as_str()).chain(parts) {
            if let Err(e) = self.forget(f) {
                result = Err(e);
            }
        }
        result
    }

    /// Downloads `a` into the cache from the first of its addresses that
    /// works, resuming interrupted attempts, and returns its path once
    /// `check` accepts it, with what the server said it is (nothing for a
    /// file on this computer). An older file of its name stays until then.
    fn fetch(
        &self,
        a: &Fetch,
        rep: &Reporter,
        check: &dyn Fn(&Path) -> Result<()>,
    ) -> Result<(PathBuf, PartialInfo)> {
        let dest = self.dir.join(&a.file);
        if a.urls.is_empty() {
            return Err(EngineError::new(
                Code::DownloadFailed,
                format!("{} has no download address", a.file),
            )
            .hint(a.note.as_deref().unwrap_or(
                "Download the file yourself, then choose it with Use a file I already downloaded.",
            ))
            .into());
        }
        let partial = self.dir.join(format!("{}.partial", a.file));
        let mut last_err = None;
        for url in &a.urls {
            // Attempts in a row that got nothing new: a long download may
            // stall many times. Bytes fetched again after starting over
            // aren't new.
            let mut fruitless = 0u32;
            let mut furthest = 0u64;
            let mut tries = 0u32;
            let mut restarted = false;
            loop {
                tools::app_still_there(DOWNLOAD_STOPS)?;
                tries += 1;
                let before = fs::metadata(&partial).map(|m| m.len()).unwrap_or(0);
                match self.download(url, &partial, a, rep) {
                    Ok(resumed) => match check(&partial) {
                        Ok(()) => {
                            let info = Some(read_sidecar(&partial))
                                .filter(|i| i.url == *url)
                                .unwrap_or_default();
                            // An older file's marker isn't this one's.
                            let _ = fs::remove_file(self.marker_for(&a.file));
                            fs::rename(&partial, &dest)?;
                            let _ = fs::remove_file(sidecar(&partial));
                            return Ok((dest, info));
                        }
                        Err(e) => {
                            // Nothing is wrong with one for a newer
                            // installer: that one goes on from what is here.
                            if crate::package::is_for_newer_installer(&e) {
                                return Err(e);
                            }
                            discard(&partial);
                            // Not one this installer can use: the same bytes
                            // again won't be either.
                            if crate::error::code_of(&e).0 == Code::BadPackage {
                                return Err(e);
                            }
                            if resumed && !restarted {
                                // The file may have changed on the server
                                // between the pieces: once more from zero.
                                restarted = true;
                                rep.warn(format!(
                                    "{}: the resumed download doesn't match; downloading it again from the start",
                                    a.file
                                ));
                                continue;
                            }
                            last_err = Some(e);
                            break;
                        }
                    },
                    Err(e) if drive_full(&e) => return Err(self.no_room(&a.file)),
                    // The app went away: not the server's fault, and nobody
                    // is there for another try.
                    Err(e) if crate::error::code_of(&e).0 == Code::Cancelled => return Err(e),
                    Err(e) => {
                        let missing = e.downcast_ref::<NotPublished>().is_some();
                        let after = fs::metadata(&partial).map(|m| m.len()).unwrap_or(0);
                        if after <= before {
                            fruitless += 1;
                        } else if after > furthest {
                            furthest = after;
                            fruitless = 0;
                        }
                        // An answer that refuses the file is no outage.
                        let outage = self.connected.get() && e.is::<ureq::Error>();
                        let most = if furthest > 0 || outage {
                            TRIES_UNDER_WAY
                        } else {
                            TRIES
                        };
                        rep.warn(format!(
                            "{url}: {e:#} (attempt {tries}; {fruitless} of {most} without progress)"
                        ));
                        last_err = Some(e);
                        if missing || fruitless >= most || tries >= 100 {
                            break; // asking again won't help
                        }
                        std::thread::sleep(self.retry_delay * fruitless.max(1));
                    }
                }
            }
        }
        let e = last_err.unwrap();
        if crate::error::code_of(&e).0 == Code::HashMismatch {
            return Err(e);
        }
        Err(EngineError::new(
            Code::DownloadFailed,
            format!("couldn't download {}: {e:#}", a.file),
        )
        .hint(a.note.as_deref().unwrap_or(
            "Check the internet connection, or download the file yourself and choose it with Use a file I already downloaded.",
        ))
        .into())
    }

    /// The drive filled up during the download of `file`. What is here of it
    /// stays, for the next try to go on from.
    fn no_room(&self, file: &str) -> anyhow::Error {
        EngineError::new(
            Code::NotEnoughSpace,
            format!(
                "the drive of {} is full; {file} isn't downloaded completely",
                self.dir.display()
            ),
        )
        .hint("Choose a workspace on a drive with more free space (not FAT32), or free some space.")
        .into()
    }

    /// Downloads `url` to `partial`, resuming from its current length when
    /// its `.partial.json` shows it's the same file from the same server
    /// (else starting over). Returns whether it continued earlier bytes.
    fn download(&self, url: &str, partial: &Path, a: &Fetch, rep: &Reporter) -> Result<bool> {
        if let Some(local) = url.strip_prefix("file://") {
            copy_with_progress(Path::new(local), partial, &a.file, a.size, rep)?;
            return Ok(false);
        }
        let info_path = sidecar(partial);
        let mut info = read_sidecar(partial);
        let mut have = fs::metadata(partial).map(|m| m.len()).unwrap_or(0);
        let sha = a.sha256.clone().unwrap_or_default();
        let same = info.url == url && info.sha256 == sha && a.size.is_none_or(|s| info.size == s);
        if have > 0 && (!same || (info.size > 0 && have > info.size)) {
            rep.info(format!(
                "Starting {} again: the partial download doesn't belong to this file",
                a.file
            ));
            discard(partial);
            have = 0;
        }
        if have == 0 || !same {
            info = PartialInfo {
                url: url.to_string(),
                sha256: sha,
                size: a.size.unwrap_or(0),
                etag: None,
                last_modified: None,
            };
        }
        if info.size > 0 && have == info.size {
            return Ok(true);
        }
        let agent: ureq::Agent = ureq::Agent::config_builder()
            .timeout_connect(Some(Duration::from_secs(30)))
            .timeout_recv_response(Some(self.read_timeout))
            .timeout_per_read(Some(self.read_timeout))
            .http_status_as_error(false)
            .user_agent(format!("thimsy-installer/{}", crate::VERSION))
            .build()
            .into();
        // The bytes as stored: a compressed transfer can't be resumed by
        // byte offset.
        let mut req = agent.get(url).header("Accept-Encoding", "identity");
        if have > 0 {
            req = req.header("Range", &format!("bytes={have}-"));
            // Only continue if the server still has the same file.
            if let Some(v) = info.etag.as_ref().or(info.last_modified.as_ref()) {
                req = req.header("If-Range", v);
            }
        }
        let resp = req.call().with_context(|| format!("connecting to {url}"))?;
        self.connected.set(true);
        let status = resp.status().as_u16();
        let header = |name: &str| {
            resp.headers()
                .get(name)
                .and_then(|v| v.to_str().ok())
                .map(str::to_string)
        };
        let etag = header("etag");
        let last_modified = header("last-modified");
        let resumed = match status {
            206 => {
                let range = header("content-range").unwrap_or_default();
                let changed = match (&info.etag, &etag) {
                    (Some(old), Some(new)) => old != new,
                    _ => {
                        info.last_modified.is_some()
                            && last_modified.is_some()
                            && info.last_modified != last_modified
                    }
                };
                match content_range_start(&range) {
                    Some((start, None)) if start == have && !changed => {}
                    Some((start, Some(total)))
                        if start == have && (info.size == 0 || total == info.size) && !changed =>
                    {
                        info.size = total;
                    }
                    // Not the bytes asked for, or a different file now.
                    _ => {
                        discard(partial);
                        anyhow::bail!(
                            "the server sent {range:?} for a resume at byte {have}; starting over"
                        );
                    }
                }
                true
            }
            200 => {
                let len: Option<u64> = header("content-length").and_then(|v| v.trim().parse().ok());
                match (a.size, len) {
                    (None, _) => info.size = len.unwrap_or(0),
                    // Another file: said now, not after downloading it, and
                    // what is here of the right one stays. (A compressed
                    // answer's length says nothing.)
                    (Some(size), Some(len))
                        if len != size && header("content-encoding").is_none() =>
                    {
                        anyhow::bail!("the server's file is {len} bytes, expected {size}")
                    }
                    _ => {}
                }
                false
            }
            416 => {
                discard(partial);
                anyhow::bail!("the server can't resume at byte {have} (HTTP 416); starting over");
            }
            404 | 410 => return Err(NotPublished.into()),
            _ => anyhow::bail!("server answered HTTP {status}"),
        };
        if etag.is_some() || last_modified.is_some() || !resumed {
            info.etag = etag;
            info.last_modified = last_modified;
        }
        // 0 when neither the catalog nor the server said how large it is.
        let total = info.size;
        if total > a.max {
            anyhow::bail!("the server's file is {total} bytes, far more than expected");
        }
        let limit = if total > 0 { total } else { a.max };
        let (mut file, mut done) = if resumed {
            (OpenOptions::new().append(true).open(partial)?, have)
        } else {
            (File::create(partial)?, 0)
        };
        // Only now that an older version's bytes are gone: they must never
        // be continued as this one's.
        util::write_atomic(&info_path, &serde_json::to_vec(&info)?)?;
        let mut body = resp.into_body().into_reader();
        let mut buf = vec![0u8; 1 << 20];
        loop {
            let n = body.read(&mut buf).context("download interrupted")?;
            if n == 0 {
                break;
            }
            if done + n as u64 > limit {
                drop(file);
                discard(partial);
                anyhow::bail!("{} is larger than expected", a.file);
            }
            file.write_all(&buf[..n])?;
            done += n as u64;
            rep.progress_for("Downloading {file}", &a.file, done, total);
            // What is here stays, for the next build to go on from.
            tools::app_still_there(DOWNLOAD_STOPS)?;
        }
        file.sync_all()?;
        if total > 0 && done != total {
            anyhow::bail!("download stopped at {done} of {total} bytes");
        }
        Ok(resumed)
    }
}

/// Where a download ends once its app is gone.
const DOWNLOAD_STOPS: &str = "stopped downloading; the next build goes on from here";

/// `<file>.partial.json` next to `<file>.partial`.
fn sidecar(partial: &Path) -> PathBuf {
    let mut s = partial.as_os_str().to_owned();
    s.push(".json");
    PathBuf::from(s)
}

/// What is recorded about a partial download; an empty record when nothing is.
fn read_sidecar(partial: &Path) -> PartialInfo {
    fs::read(sidecar(partial))
        .ok()
        .and_then(|b| serde_json::from_slice(&b).ok())
        .unwrap_or_default()
}

/// Removes a partial download and what's recorded about it.
fn discard(partial: &Path) {
    let _ = fs::remove_file(partial);
    let _ = fs::remove_file(sidecar(partial));
}

/// (start, total) of a `Content-Range: bytes START-END/TOTAL` header; no
/// total when the server doesn't say (`*`).
fn content_range_start(v: &str) -> Option<(u64, Option<u64>)> {
    let rest = v.trim().strip_prefix("bytes ")?;
    let (range, total) = rest.split_once('/')?;
    let (start, _) = range.split_once('-')?;
    let total = match total.trim() {
        "*" => None,
        t => Some(t.parse().ok()?),
    };
    Some((start.trim().parse().ok()?, total))
}

/// Whether `e` came from a drive (or the user's share of it) being full.
pub(crate) fn drive_full(e: &anyhow::Error) -> bool {
    use std::io::ErrorKind::{QuotaExceeded, StorageFull};
    e.chain()
        .filter_map(|c| c.downcast_ref::<std::io::Error>())
        .any(|c| matches!(c.kind(), StorageFull | QuotaExceeded))
}

/// Copies `src` to `dst`: exactly `size` bytes when that's known, else the
/// whole file.
fn copy_with_progress(
    src: &Path,
    dst: &Path,
    file: &str,
    size: Option<u64>,
    rep: &Reporter,
) -> Result<()> {
    let mut i = File::open(src).with_context(|| format!("opening {}", src.display()))?;
    let n = match size {
        Some(n) => n,
        None => i.metadata()?.len(),
    };
    let mut o = File::create(dst)?;
    util::copy_exact(&mut i, &mut o, n, &mut |d| {
        rep.progress_for("Importing {file}", file, d, n)
    })
    .with_context(|| format!("copying {} to {}", src.display(), dst.display()))?;
    o.sync_all()?;
    Ok(())
}

/// The server has no file at the address (HTTP 404): typically a release
/// that is still a draft. Not retried.
#[derive(Debug)]
struct NotPublished;

impl std::fmt::Display for NotPublished {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(
            f,
            "the file isn't public at this address (HTTP 404); its release may still be a draft"
        )
    }
}

impl std::error::Error for NotPublished {}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::events::MemorySink;
    use std::sync::Arc;

    fn art(file: &str, data: &[u8], urls: Vec<String>) -> Artifact {
        Artifact {
            id: file.into(),
            file: file.into(),
            size: data.len() as u64,
            sha256: util::sha256_hex(data),
            urls,
            note: None,
        }
    }

    #[test]
    fn picked_package_parts_are_ordered_and_must_be_complete() {
        let d = tempfile::tempdir().unwrap();
        let touch_in = |dir: &Path, name: &str| {
            std::fs::create_dir_all(dir).unwrap();
            let p = dir.join(name);
            std::fs::write(&p, name.as_bytes()).unwrap();
            p
        };
        let touch = |name: &str| touch_in(d.path(), name);
        let (p1, p2, p3) = (
            touch("pack.tar.001"),
            touch("pack.tar.002"),
            touch("pack.tar.003"),
        );
        // Other numbered files next to them aren't parts of this package.
        touch("fw.7z.001");
        touch("pack.tar.000");
        let all = [p1.clone(), p2.clone(), p3.clone()];
        // Chosen in any order: put in order.
        let got = picked_package(None, &[p3.clone(), p1.clone(), p2.clone()]).unwrap();
        assert_eq!(got, all);
        // Only some chosen, or the same one twice: the rest are found next
        // to them.
        for pick in [
            vec![p1.clone()],
            vec![p2.clone()],
            vec![p3.clone()],
            vec![p1.clone(), p3.clone()],
            vec![p1.clone(), p1.clone()],
        ] {
            assert_eq!(picked_package(None, &pick).unwrap(), all, "{pick:?}");
        }

        // A gap below the highest part chosen: bad_input naming what's
        // missing.
        let gap = d.path().join("gap");
        let g1 = touch_in(&gap, "pack.tar.001");
        let g3 = touch_in(&gap, "pack.tar.003");
        let err = picked_package(None, &[g1.clone(), g3]).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
        let msg = err.to_string();
        assert!(
            msg.contains("missing: pack.tar.002") && !msg.contains("more"),
            "{msg}"
        );
        // A gap after the highest part chosen: the parts up to it, and the
        // part after them is the one to name if they're cut short (so are
        // a part still downloading, and a stray part past a gap).
        touch_in(&gap, "pack.tar.004.crdownload");
        touch_in(&gap, "pack.tar.005");
        let got = picked_package(None, std::slice::from_ref(&g1)).unwrap();
        assert_eq!(got, std::slice::from_ref(&g1));
        assert_eq!(next_part(&got).as_deref(), Some("pack.tar.002"));
        // The first part missing.
        let late = d.path().join("late");
        let l2 = touch_in(&late, "pack.tar.002");
        let err = picked_package(None, std::slice::from_ref(&l2)).unwrap_err();
        assert!(err.to_string().contains("missing: pack.tar.001"), "{err}");
        // Many missing: the first few are named.
        let far = d.path().join("far");
        let f1 = touch_in(&far, "pack.tar.001");
        let f10 = touch_in(&far, "pack.tar.010");
        let msg = picked_package(None, &[f1, f10]).unwrap_err().to_string();
        assert!(
            msg.contains(
                "pack.tar.002, pack.tar.003, pack.tar.004, pack.tar.005, pack.tar.006 and 3 more"
            ),
            "{msg}"
        );
        // A part number that doesn't fit is no part number.
        let huge = d.path().join("huge");
        let h1 = touch_in(&huge, "pack.tar.001");
        touch_in(&huge, "pack.tar.99999999999");
        assert_eq!(
            picked_package(None, std::slice::from_ref(&h1)).unwrap(),
            [h1]
        );

        // Parts in two folders: each folder's parts count.
        let x = d.path().join("x");
        let y = d.path().join("y");
        let x1 = touch_in(&x, "pack.tar.001");
        let y2 = touch_in(&y, "pack.tar.002");
        let y3 = touch_in(&y, "pack.tar.003");
        assert_eq!(
            picked_package(None, &[x1.clone(), y2.clone()]).unwrap(),
            [x1.clone(), y2, y3]
        );
        // The same part twice from different folders: bad_input.
        let y1 = touch_in(&y, "pack.tar.001");
        let err = picked_package(None, &[x1.clone(), y1]).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
        assert!(err.to_string().contains("same part number"), "{err}");
        // Parts of two different names with one missing: bad_input.
        let other = touch_in(&x, "other.tar.003");
        let err = picked_package(None, &[x1, other]).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
        assert!(err.to_string().contains("different files"), "{err}");

        // Every part chosen, renamed by a browser downloading them again
        // (so of two names), next to a stray part past a gap: those parts,
        // in order.
        let again = d.path().join("again");
        let r1 = touch_in(&again, "pack.tar (1).001");
        let r2 = touch_in(&again, "pack.tar (1).002");
        let r3 = touch_in(&again, "pack.tar.003");
        touch_in(&again, "pack.tar.005");
        touch_in(&again, "pack.tar (1).004.part");
        let mixed = [r1.clone(), r2.clone(), r3.clone()];
        assert_eq!(
            picked_package(None, &[r3.clone(), r2.clone(), r1.clone()]).unwrap(),
            mixed
        );
        assert_eq!(next_part(&mixed).as_deref(), Some("pack.tar.004"));
        // The first two chosen: the rest of their name found next to them.
        assert_eq!(
            picked_package(None, std::slice::from_ref(&r1)).unwrap(),
            [r1, r2]
        );

        // Package parts the size of the official firmware's parts: the
        // firmware only by name once a part of their name is a package's.
        let src: Source = serde_json::from_value(serde_json::json!({
            "id": "fw", "name": "fw", "kind": "archive7z",
            "parts": [{"id": "fw-001", "file": "fw.7z.001", "size": 4, "sha256": "x"}],
            "contains": "fw.pac",
            "container": {"format": "pac", "size": 99, "sha256": "x"},
        }))
        .unwrap();
        let sized = d.path().join("sized");
        let write = |name: &str, len: usize| {
            let p = sized.join(name);
            std::fs::create_dir_all(&sized).unwrap();
            std::fs::write(&p, vec![0u8; len]).unwrap();
            p
        };
        let s1 = write("big.tar.001", 4);
        let s2 = write("big.tar.002", 4);
        let s3 = write("big.tar.003", 2);
        let fw = write("fw.7z.001", 4);
        let fw_renamed = write("fw (1).7z.001", 4);
        let whole = [s1.clone(), s2.clone(), s3.clone()];
        for pick in [
            vec![s1.clone(), s2.clone(), s3.clone(), fw.clone()],
            vec![s3.clone(), fw.clone()],
            vec![s2.clone(), s3.clone()],
        ] {
            assert_eq!(
                picked_package(Some(&src), &pick).unwrap(),
                whole,
                "{pick:?}"
            );
        }
        // Firmware parts alone, under their name or another: no package.
        assert!(picked_package(Some(&src), &[fw, fw_renamed])
            .unwrap()
            .is_empty());

        // Renamed copies: in the order chosen. One file: the package.
        let (a, b) = (touch("download (1).bin"), touch("download (2).bin"));
        assert_eq!(
            picked_package(None, &[a.clone(), b.clone()]).unwrap(),
            [a.clone(), b]
        );
        assert_eq!(picked_package(None, std::slice::from_ref(&a)).unwrap(), [a]);
        // A lone numbered file with nothing next to it: the package.
        let lone = touch_in(&d.path().join("lone"), "renamed.001");
        assert_eq!(
            picked_package(None, std::slice::from_ref(&lone)).unwrap(),
            [lone]
        );
        // Folders aren't picked files.
        assert!(picked_package(None, &[d.path().to_path_buf()])
            .unwrap()
            .is_empty());
    }

    #[test]
    fn packages_in_folders_are_found_by_name() {
        let d = tempfile::tempdir().unwrap();
        let dir = d.path().to_path_buf();
        let find = || package_in_folders(std::slice::from_ref(&dir), "dev-x", "heavy", None);
        std::fs::write(dir.join("Thimsy-1.0a-dev-x-light.tar"), b"x").unwrap();
        std::fs::write(dir.join("notes.txt"), b"x").unwrap();
        assert_eq!(find().unwrap(), None);
        for n in [
            "Thimsy-1.0b-dev-x-heavy.tar.002",
            "Thimsy-1.0b-dev-x-heavy.tar.001",
        ] {
            std::fs::write(dir.join(n), b"x").unwrap();
        }
        assert_eq!(
            find().unwrap().unwrap(),
            [
                dir.join("Thimsy-1.0b-dev-x-heavy.tar.001"),
                dir.join("Thimsy-1.0b-dev-x-heavy.tar.002")
            ]
        );
        std::fs::write(dir.join("Thimsy-1.0a-dev-x-heavy.tar"), b"x").unwrap();
        let err = find().unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
    }

    /// Parts that don't start at 001 or have a gap are neither passed over
    /// for a download nor for an older package in the same folder.
    #[test]
    fn package_parts_missing_from_a_folder_are_named() {
        let d = tempfile::tempdir().unwrap();
        let dir = d.path().to_path_buf();
        let find = || package_in_folders(std::slice::from_ref(&dir), "dev-x", "heavy", None);
        let put = |name: &str| std::fs::write(dir.join(name), b"x").unwrap();
        put("Thimsy-1.0b-dev-x-heavy.tar.003");
        put("Thimsy-1.0b-dev-x-heavy.tar.001.crdownload");
        let err = find().unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
        let want = "missing: Thimsy-1.0b-dev-x-heavy.tar.001, Thimsy-1.0b-dev-x-heavy.tar.002";
        assert!(err.to_string().ends_with(want), "{err}");
        // A package in another folder is used.
        let other = tempfile::tempdir().unwrap();
        let whole = other.path().join("Thimsy-1.0b-dev-x-heavy.tar");
        std::fs::write(&whole, b"x").unwrap();
        let both = [dir.clone(), other.path().to_path_buf()];
        let got = package_in_folders(&both, "dev-x", "heavy", None).unwrap();
        assert_eq!(got, Some(vec![whole]));
        // An older package next to them isn't used in their place.
        put("Thimsy-1.0a-dev-x-heavy.tar");
        let msg = find().unwrap_err().to_string();
        assert!(msg.contains("more than one"), "{msg}");
    }

    #[test]
    fn import_then_cache_hit_and_bad_hash() {
        let ws = tempfile::tempdir().unwrap();
        let imp = tempfile::tempdir().unwrap();
        let data = b"hello thimsy".repeat(1000);
        std::fs::write(imp.path().join("a.bin"), &data).unwrap();
        let rep = Reporter::new(Arc::new(MemorySink::default()));
        let cache = Cache::new(ws.path().join("cache"), vec![imp.path().to_path_buf()]).unwrap();
        let a = art("a.bin", &data, vec![]);
        let p = cache.get(&a, &rep).unwrap();
        assert_eq!(std::fs::read(&p).unwrap(), data);
        // second call: cache hit even after the import folder is gone
        drop(imp);
        assert_eq!(cache.get(&a, &rep).unwrap(), p);
        // wrong hash from a file:// URL
        let src = ws.path().join("src.bin");
        std::fs::write(&src, b"other").unwrap();
        let mut bad = art("b.bin", b"other", vec![format!("file://{}", src.display())]);
        bad.sha256 = "0".repeat(64);
        let err = cache.get(&bad, &rep).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch);
        // no URL and no import → download_failed with a hint
        let none = art("c.bin", b"x", vec![]);
        let err = cache.get(&none, &rep).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::DownloadFailed);
    }

    /// A folder stands for a file on a drive that stops reading: Windows
    /// refuses to open it, the others to read it.
    #[test]
    fn an_import_that_cannot_be_read_is_named() {
        let ws = tempfile::tempdir().unwrap();
        let rep = Reporter::new(Arc::new(MemorySink::default()));
        let src = ws.path().join("fw.7z.001");
        std::fs::create_dir(&src).unwrap();
        let dst = ws.path().join("copy");
        let err = copy_with_progress(&src, &dst, "fw.7z.001", Some(100), &rep).unwrap_err();
        let msg = format!("{err:#}");
        assert!(msg.contains(&src.display().to_string()), "{msg}");
        assert!(!msg.contains("unexpected end of input"), "{msg}");
    }

    /// The mark that a file was checked is for the file under its final
    /// name: a checked file that can't be moved there leaves none.
    #[test]
    fn a_checked_file_that_cannot_be_moved_into_place_is_not_marked() {
        let ws = tempfile::tempdir().unwrap();
        let rep = Reporter::new(Arc::new(MemorySink::default()));
        let src = ws.path().join("a.bin");
        std::fs::write(&src, b"good").unwrap();
        // Something the file can't replace is in its place.
        let dir = ws.path().join("cache");
        std::fs::create_dir_all(dir.join("a.bin").join("x")).unwrap();
        let a = art("a.bin", b"good", vec![]);
        let picked = Cache::new(dir.clone(), vec![src.clone()]).unwrap();
        picked.get(&a, &rep).unwrap_err();
        assert!(!dir.join("a.bin.ok").exists());
        let downloads = Cache::new(dir.clone(), vec![]).unwrap();
        let a = art("a.bin", b"good", vec![format!("file://{}", src.display())]);
        downloads.get(&a, &rep).unwrap_err();
        assert!(!dir.join("a.bin.ok").exists());
    }

    /// A damaged copy doesn't hide a good one, in the cache or in another
    /// folder; when there is no good one, the damaged file is named.
    #[test]
    fn a_damaged_import_is_passed_over_or_named() {
        let ws = tempfile::tempdir().unwrap();
        let rep = Reporter::new(Arc::new(MemorySink::default()));
        let put = |dir: &str, data: &[u8]| {
            let dir = ws.path().join(dir);
            std::fs::create_dir_all(&dir).unwrap();
            std::fs::write(dir.join("a.bin"), data).unwrap();
            dir
        };
        let bad = put("bad", b"evil");
        let good = put("good", b"good");
        let a = art("a.bin", b"good", vec![]);
        // Two folders, the damaged copy in the first.
        let cache = Cache::new(ws.path().join("c1"), vec![bad.clone(), good]).unwrap();
        let p = cache.get(&a, &rep).unwrap();
        assert_eq!(std::fs::read(p).unwrap(), b"good");
        // A good copy in the cache that was never checked.
        let cache = Cache::new(put("c2", b"good"), vec![bad.clone()]).unwrap();
        let p = cache.get(&a, &rep).unwrap();
        assert_eq!(std::fs::read(p).unwrap(), b"good");
        // Only the damaged one: named, and no copy of it stays.
        let cache = Cache::new(ws.path().join("c3"), vec![bad.clone()]).unwrap();
        let err = cache.get(&a, &rep).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch);
        let file = bad.join("a.bin");
        assert!(
            err.to_string().contains(&file.display().to_string()),
            "{err}"
        );
        assert_eq!(std::fs::read_dir(&cache.dir).unwrap().count(), 0);
    }
}
