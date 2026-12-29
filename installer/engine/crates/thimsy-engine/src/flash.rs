//! Writing a finished build to the device with the bundled tool for its
//! family. Unisoc devices use `spd_dump` fed partition by partition from the
//! PAC, with the vendor's NV and calibration partitions backed up and never
//! written.

use crate::awake::Awake;
use crate::catalog::{Catalog, Device};
use crate::error::{Code, EngineError};
use crate::events::Reporter;
use crate::host::Host;
use crate::job::{self, JobRecord};
use crate::pac::{self, Pac};
use crate::resolve;
use crate::tools::{self, Answer, Invocation};
use crate::util;
use anyhow::{bail, Context, Result};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Mode {
    /// Fresh install: every flashable partition, data erased.
    Full,
    /// Only the partitions Thimsy changes; data kept.
    Update,
}

impl Mode {
    pub fn parse(s: &str) -> Result<Mode> {
        match s {
            "full" => Ok(Mode::Full),
            "update" => Ok(Mode::Update),
            _ => bail!("mode must be full or update"),
        }
    }
}

#[derive(Debug, Clone)]
pub struct FlashOptions {
    pub job: PathBuf,
    pub mode: Mode,
    pub dry_run: bool,
    pub host: Host,
}

#[derive(Debug, Clone, Serialize)]
pub struct Write {
    pub entry: String,
    /// Position in the PAC (IDs can repeat, e.g. two `UBOOTLoader`s).
    pub index: usize,
    pub partition: String,
    pub bytes: u64,
}

/// A loader sent to the device's memory before anything else.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct Fdl {
    pub id: String,
    /// Position in the PAC of the entry `address` belongs to.
    pub index: usize,
    pub address: u64,
}

/// What will happen, computed before anything touches the device.
#[derive(Debug, Clone, Serialize)]
pub struct SpdPlan {
    pub fdl: Vec<Fdl>,
    /// Partitions read off the device first, each at its full size.
    pub backups: Vec<Write>,
    pub writes: Vec<Write>,
    pub erases: Vec<String>,
    /// Device partitions (name, MiB) that must match the firmware's
    /// partition table before the first write: everything backed up,
    /// written, erased or read for `base` that the table lists.
    pub checks: Vec<(String, u64)>,
    /// Update mode: images the update relies on but doesn't write (recipe
    /// `update_check`), read back from the device (the PAC entry's size)
    /// and compared with the PAC before the first write.
    pub base: Vec<Write>,
    /// The writes that are read back and compared with their image once
    /// everything is written (recipe `read_back`).
    pub read_back: Vec<Write>,
}

/// Device-unique data (NV, calibration, factory test results) that is never
/// written or erased, whatever a recipe or PAC says.
const PROTECTED: &[&str] = &["prodnv", "miscdata", "nvram", "nvdata", "persist", "calinv"];

/// The one partition a fresh install erases although recipes list its entry
/// in `never_write`: Android formats it on the first boot.
const USERDATA: &str = "userdata";

/// What `spd_dump` prints when it wants an operation confirmed (`Answer
/// "yes" to confirm the "write partition" command: `, no newline).
pub const SPD_PROMPT: &str = "Answer \"yes\"";

/// Has the bundled `spd_dump` ask before it goes on (a command of
/// `installer/tools/spd_dump.patch`): "yes" runs the rest of its command
/// line, any other line is commands to run in place of that rest.
/// Unanswered, it stops and leaves the device in its loader.
const SPD_ASK: &str = "ask";

/// Where `spd_dump partition_list` writes the device's table (in the run's
/// backup folder).
pub const DEVICE_PARTITIONS: &str = "device-partitions.xml";

/// Written next to each run's backups: which device and partition table
/// they came from, and when.
pub const DEVICE_INFO: &str = "device.json";

/// Next to them too, once they're complete: each backup's sha256, as
/// `sha256sum -c` reads it.
pub const BACKUP_SUMS: &str = "SHA256SUMS";

/// File (in the run's backup folder) a partition is read into to be
/// compared: an update's base before the first write, or what was just
/// written (never the same partition).
fn base_file(partition: &str) -> String {
    format!("check-{}.img", partition.to_ascii_lowercase())
}

/// Records which image the files in `flash/` were unpacked from.
const STAMP: &str = ".image-sha256";

/// Whether a partition's name can also name its files (in `flash/` and the
/// run's backup folder, on every OS) and stand on `spd_dump`'s command line:
/// letters, digits, `_`, `-` and `.`, as firmware uses. Never a path, an
/// option or a name Windows keeps for itself.
fn plain_partition(name: &str) -> bool {
    crate::storage::plain_name(name)
        && !name.starts_with(['-', '.'])
        && name
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.'))
}

/// Refuses an image bigger than the partition it goes to (or, for an
/// update's check, is compared with): `spd_dump` would only find out when it
/// gets there, with earlier partitions already written.
fn check_fits(cfg: &pac::Config, w: &Write) -> Result<()> {
    // Outside the table: see `unchecked_partitions`.
    let Some(t) = cfg.partition(&w.partition) else {
        return Ok(());
    };
    if t.mib < pac::REST_OF_DISK && w.bytes > t.mib << 20 {
        bail!(
            "this firmware's image for {} is {} bytes, more than its {} MiB partition holds; nothing was written",
            w.partition,
            w.bytes,
            t.mib
        );
    }
    Ok(())
}

/// Every partition's name must be usable as a file name, and every file of
/// the run must have a name of its own, ignoring case (as Windows and macOS
/// do): two images in one file would write one of them to both partitions.
fn check_names(plan: &SpdPlan) -> Result<()> {
    let names = plan
        .fdl
        .iter()
        .map(|f| &f.id)
        .chain(
            plan.backups
                .iter()
                .chain(&plan.writes)
                .chain(&plan.base)
                .map(|w| &w.partition),
        )
        .chain(&plan.erases);
    for n in names {
        if !plain_partition(n) {
            bail!("this firmware names a partition {n:?}, which the installer can't use; nothing was written");
        }
    }
    let unpacked = plan
        .fdl
        .iter()
        .map(|f| file_for(&f.id))
        .chain(plan.writes.iter().map(|w| file_for(&w.partition)));
    let read = plan.backups.iter().map(|b| file_for(&b.partition)).chain(
        plan.base
            .iter()
            .chain(&plan.read_back)
            .map(|b| base_file(&b.partition)),
    );
    let erased = plan
        .writes
        .iter()
        .map(|w| &w.partition)
        .chain(&plan.erases)
        .map(|n| n.to_ascii_lowercase());
    once_each("written", unpacked)?;
    once_each("read", read)?;
    once_each("written or erased", erased)
}

fn once_each(what: &str, names: impl Iterator<Item = String>) -> Result<()> {
    let mut seen = BTreeSet::new();
    for n in names {
        if !seen.insert(n.clone()) {
            bail!("{n} would be {what} more than once by this install; nothing was written");
        }
    }
    Ok(())
}

pub fn spd_plan(d: &Device, p: &Pac, mode: Mode) -> Result<SpdPlan> {
    let f = d.flash.as_ref().context("device has no flash recipe")?;
    let cfg = p.config()?;
    let pairs = pac::pair(p, &cfg)?;
    if cfg.partitions.is_empty() {
        bail!("the PAC config has no <Partitions> table, so the device's layout can't be checked");
    }
    // A misspelt name would silently protect nothing.
    for n in &f.never_write {
        if !p.entries.iter().any(|e| &e.id == n) {
            bail!("never_write names {n}, which isn't an entry in the PAC");
        }
    }
    let mut fdl = Vec::new();
    for id in &f.fdl {
        // The entry and its own load address, never a file that happens to
        // have the loader's name.
        let (e, c) = pairs
            .iter()
            .find(|(e, _)| &e.id == id && e.size > 0)
            .with_context(|| format!("the PAC has no {id} with data"))?;
        if c.base == 0 {
            bail!("{id} has no load address in the PAC config");
        }
        fdl.push(Fdl {
            id: id.clone(),
            index: e.index,
            address: c.base,
        });
    }
    let mut backups = Vec::new();
    let mut writes = Vec::new();
    for (e, c) in &pairs {
        let Some(block) = &c.block else { continue };
        if c.backup {
            // The whole partition, not just the size of the PAC's image.
            let part = cfg.partition(block).with_context(|| {
                format!("backup partition {block} isn't in the PAC's partition table")
            })?;
            if part.mib == 0 || part.mib >= pac::REST_OF_DISK {
                bail!("backup partition {block} has no fixed size");
            }
            backups.push(Write {
                entry: e.id.clone(),
                index: e.index,
                partition: block.clone(),
                bytes: part.mib << 20,
            });
            continue;
        }
        if e.size == 0
            || c.kind.starts_with("Erase")
            || f.fdl.contains(&e.id)
            || f.never_write.contains(&e.id)
        {
            continue;
        }
        let wanted = match mode {
            Mode::Full => true,
            Mode::Update => f.update.contains(&e.id),
        };
        if wanted {
            writes.push(Write {
                entry: e.id.clone(),
                index: e.index,
                partition: block.clone(),
                bytes: e.size,
            });
        }
    }
    if mode == Mode::Update {
        for u in &f.update {
            if !writes.iter().any(|w| &w.entry == u) {
                bail!("update entry {u} isn't a writable PAC entry");
            }
        }
    }
    let erases = if mode == Mode::Full {
        f.erase_full.clone()
    } else {
        Vec::new()
    };
    // Safety: nothing backed up or named like NV/calibration is written or
    // erased, whatever the recipe says.
    let backed_up: Vec<String> = backups
        .iter()
        .map(|b| b.partition.to_ascii_lowercase())
        .collect();
    let touched = writes
        .iter()
        .map(|w| ("write", &w.partition))
        .chain(erases.iter().map(|e| ("erase", e)));
    for (what, name) in touched {
        let n = name.to_ascii_lowercase();
        if PROTECTED.contains(&n.as_str()) || backed_up.contains(&n) {
            bail!("refusing to {what} protected partition {name}");
        }
    }
    // `never_write` names PAC entries, but protects their partitions: from
    // another entry that writes the same one, and from being erased.
    let never: Vec<&String> = pairs
        .iter()
        .filter(|(e, _)| f.never_write.contains(&e.id))
        .filter_map(|(_, c)| c.block.as_ref())
        .collect();
    let kept = |name: &str| never.iter().any(|n| n.eq_ignore_ascii_case(name));
    if let Some(w) = writes.iter().find(|w| kept(&w.partition)) {
        bail!(
            "refusing to write {}: the recipe says it's never written (never_write), but {} writes it",
            w.partition,
            w.entry
        );
    }
    if let Some(e) = erases
        .iter()
        .find(|e| kept(e) && !e.eq_ignore_ascii_case(USERDATA))
    {
        bail!("refusing to erase {e}: the recipe says it's never written (never_write)");
    }
    for w in &writes {
        check_fits(&cfg, w)?;
    }
    // Every partition touched is checked against the device's table before
    // the first write, except the boot-area ones the recipe names as outside
    // it. Anything else missing from the table is refused.
    for n in &f.unchecked_partitions {
        if cfg.partition(n).is_some() {
            bail!("unchecked_partitions names {n}, which is in the PAC's partition table (and so is checked)");
        }
        let written_by_pac = pairs.iter().any(|(_, c)| {
            c.block
                .as_deref()
                .is_some_and(|b| b.eq_ignore_ascii_case(n))
        });
        if !written_by_pac {
            bail!("unchecked_partitions names {n}, which isn't a partition of any PAC entry");
        }
    }
    let mut checks: Vec<(String, u64)> = Vec::new();
    let names = backups
        .iter()
        .chain(&writes)
        .map(|w| &w.partition)
        .chain(&erases);
    for name in names {
        match cfg.partition(name) {
            Some(t) => {
                if !checks.iter().any(|(n, _)| n.eq_ignore_ascii_case(name)) {
                    checks.push((name.clone(), t.mib));
                }
            }
            None if f
                .unchecked_partitions
                .iter()
                .any(|u| u.eq_ignore_ascii_case(name)) => {}
            None => bail!(
                "{name} isn't in the PAC's partition table, so it can't be checked on the device before it's written or erased"
            ),
        }
    }
    if checks.is_empty() {
        bail!("nothing this flash touches is in the PAC's partition table, so the device can't be checked");
    }
    // What the plan showed the user is what gets written.
    let shown = match mode {
        Mode::Full => &f.writes_full,
        Mode::Update => &f.writes_update,
    };
    let lower = |v: &mut Vec<String>| {
        v.iter_mut().for_each(|n| *n = n.to_ascii_lowercase());
        v.sort();
    };
    let mut want: Vec<String> = shown.clone();
    let mut got: Vec<String> = writes.iter().map(|w| w.partition.clone()).collect();
    lower(&mut want);
    lower(&mut got);
    if want != got {
        let extra: Vec<&String> = got.iter().filter(|g| !want.contains(g)).collect();
        let absent: Vec<&String> = want.iter().filter(|w| !got.contains(w)).collect();
        bail!(
            "the recipe's list of partitions to write ({}) doesn't match this firmware: it would also write {:?} and not write {:?}",
            if mode == Mode::Full { "writes_full" } else { "writes_update" },
            extra,
            absent
        );
    }
    // Update mode relies on what it doesn't write: read it back first.
    let mut base = Vec::new();
    if mode == Mode::Update {
        for id in &f.update_check {
            let mut found = false;
            for (e, c) in pairs.iter().filter(|(e, _)| &e.id == id && e.size > 0) {
                let block = c
                    .block
                    .as_ref()
                    .with_context(|| format!("update_check entry {id} has no partition"))?;
                let t = cfg.partition(block).with_context(|| {
                    format!("update_check partition {block} isn't in the PAC's partition table")
                })?;
                if writes
                    .iter()
                    .any(|w| w.partition.eq_ignore_ascii_case(block))
                {
                    bail!("update_check names {id}, which the update writes");
                }
                if !checks.iter().any(|(n, _)| n.eq_ignore_ascii_case(block)) {
                    checks.push((block.clone(), t.mib));
                }
                let image = Write {
                    entry: e.id.clone(),
                    index: e.index,
                    partition: block.clone(),
                    bytes: e.size,
                };
                check_fits(&cfg, &image)?;
                base.push(image);
                found = true;
            }
            if !found {
                bail!("update_check names {id}, which isn't a PAC entry with data");
            }
        }
        if base.is_empty() {
            bail!("update mode has nothing to check the device's base with (update_check)");
        }
    }
    // A misspelt name would silently check nothing.
    for id in &f.read_back {
        if !p.entries.iter().any(|e| &e.id == id && e.size > 0) {
            bail!("read_back names {id}, which isn't a PAC entry with data");
        }
    }
    let read_back = writes
        .iter()
        .filter(|w| f.read_back.contains(&w.entry))
        .cloned()
        .collect();
    let plan = SpdPlan {
        fdl,
        backups,
        writes,
        erases,
        checks,
        base,
        read_back,
    };
    check_names(&plan)?;
    Ok(plan)
}

/// File name used while flashing: the device partition name (unique), or
/// the FDL's ID.
fn file_for(name: &str) -> String {
    format!("{}.img", name.to_ascii_lowercase())
}

/// The run's backup folder as `spd_dump` gets it: relative to the flash
/// folder it runs in.
fn run_arg(run_dir: &Path) -> String {
    let name = run_dir.file_name().unwrap_or_default();
    format!("../backup/{}", name.to_string_lossy())
}

/// `spd_dump` commands that read each of `parts`, at its image's size, into
/// the run's backup folder (as in [`spd_invocation`]) to be compared.
fn read_commands(parts: &[Write], run_dir: &str) -> Vec<String> {
    let mut args = Vec::new();
    for b in parts {
        args.extend([
            "read_part".into(),
            b.partition.clone(),
            "0".into(),
            format!("0x{:x}", b.bytes),
            format!("{run_dir}/{}", base_file(&b.partition)),
        ]);
    }
    args
}

/// `spd_dump` commands that write each of `parts` from the flash folder;
/// each is confirmed.
fn write_commands(parts: &[Write]) -> Vec<String> {
    let mut args = Vec::new();
    for w in parts {
        args.extend([
            "write_part".into(),
            w.partition.clone(),
            file_for(&w.partition),
        ]);
    }
    args
}

/// The `spd_dump` command line. With something to read back
/// (`plan.read_back`), it asks once everything is written and erased, and
/// goes on with what it's told then (see [`SpdRun::written`]).
///
/// The device's partition table, the backups and the update-mode base
/// images are read into `run_dir` (the run's backup folder, relative to the
/// flash folder it runs in). `slow_reads`: read 4 KB at a time, whatever
/// FDL2 offers (after the FDLs, which keep their own message sizes).
pub fn spd_invocation(d: &Device, plan: &SpdPlan, run_dir: &str, slow_reads: bool) -> Invocation {
    let f = d.flash.as_ref().unwrap();
    let mut args = vec!["--wait".to_string(), f.wait_seconds.to_string()];
    args.extend(["keep_charge".into(), "1".into()]);
    for Fdl { id, address, .. } in &plan.fdl {
        args.extend(["fdl".into(), file_for(id), format!("0x{address:x}")]);
    }
    if slow_reads {
        args.extend(["blk_size".into(), "0x1000".into()]);
    }
    // Read before the first question, checked before it's answered.
    let list = if f.partition_list_4k {
        "partition_list_4k"
    } else {
        "partition_list"
    };
    args.extend([list.into(), format!("{run_dir}/{DEVICE_PARTITIONS}")]);
    for b in &plan.backups {
        args.extend([
            "read_part".into(),
            b.partition.clone(),
            "0".into(),
            format!("0x{:x}", b.bytes),
            format!("{run_dir}/{}.img", b.partition),
        ]);
    }
    args.extend(read_commands(&plan.base, run_dir));
    args.extend(write_commands(&plan.writes));
    for e in &plan.erases {
        args.extend(["erase_part".into(), e.clone()]);
    }
    let mut confirms = plan.writes.len() + plan.erases.len();
    if !plan.read_back.is_empty() {
        args.push(SPD_ASK.into());
        confirms += 1;
    }
    args.push("reset".into());
    Invocation {
        tool: "spd_dump".into(),
        args,
        stdin: vec!["yes".into(); confirms],
        answer_prompt: Some(SPD_PROMPT.into()),
    }
}

fn show_mib(mib: u64) -> String {
    if mib == pac::REST_OF_DISK {
        "the rest of the disk".into()
    } else {
        format!("{mib} MiB")
    }
}

/// Compares the device's partition table (from `spd_dump partition_list`)
/// with what the firmware expects; `wrong_device` on any difference.
pub fn check_device(checks: &[(String, u64)], device: &[pac::Partition]) -> Result<()> {
    if checks.is_empty() {
        bail!("there's nothing to compare the device's partition table with; nothing was written");
    }
    // Size differences first: they say the most about what's connected.
    let mut diffs = Vec::new();
    let mut missing = Vec::new();
    for (name, mib) in checks {
        match device.iter().find(|p| p.name.eq_ignore_ascii_case(name)) {
            None => missing.push(format!("{name} is missing")),
            Some(p) if p.mib != *mib => diffs.push(format!(
                "{name} is {} on the device, the firmware expects {}",
                show_mib(p.mib),
                show_mib(*mib)
            )),
            Some(_) => {}
        }
    }
    diffs.extend(missing);
    if diffs.is_empty() {
        return Ok(());
    }
    let more = diffs.len().saturating_sub(3);
    let mut msg = diffs.into_iter().take(3).collect::<Vec<_>>().join("; ");
    if more > 0 {
        msg.push_str(&format!("; and {more} more"));
    }
    Err(wrong_layout(format!(
        "the device's partition table doesn't match this firmware ({msg}); nothing was written"
    )))
}

fn wrong_layout(message: String) -> anyhow::Error {
    EngineError::new(Code::WrongDevice, message)
        .hint("This device's partition layout doesn't match this firmware: it's a different model, or it still runs stock firmware that needs repartitioning, which this version can't do yet.")
        .into()
}

/// Reads the table `spd_dump` saved in the run folder: (its text, parsed).
fn read_device_table(run_dir: &Path) -> Result<(String, Vec<pac::Partition>)> {
    let path = run_dir.join(DEVICE_PARTITIONS);
    let text = fs::read_to_string(&path).map_err(|e| {
        EngineError::new(
            Code::ToolFailed,
            format!("spd_dump didn't save the device's partition table ({e}); nothing was written"),
        )
    })?;
    let table = pac::parse_partition_list(&text)
        .map_err(|e| wrong_layout(format!("{e:#}; nothing was written")))?;
    Ok((text, table))
}

/// Records next to the run's backups which device and partition table
/// they came from, and when (so runs can be told apart).
fn write_device_info(run_dir: &Path, d: &Device, mode: Mode, table: &str) -> Result<()> {
    let info = serde_json::json!({
        "device": d.id,
        "device_name": d.name,
        "partition_table_sha256": util::sha256_hex(table.as_bytes()),
        "time": util::utc_iso(util::now_secs()),
        "mode": if mode == Mode::Full { "full" } else { "update" },
        "engine": crate::VERSION,
    });
    util::write_atomic(
        &run_dir.join(DEVICE_INFO),
        &serde_json::to_vec_pretty(&info)?,
    )
}

/// Update mode: every image the update relies on must be on the device
/// already, exactly as in the PAC; otherwise `full_install_needed`.
fn check_base(plan: &SpdPlan, run_dir: &Path, entries: &[job::EntryHash]) -> Result<()> {
    let mut differ = Vec::new();
    for b in &plan.base {
        let p = run_dir.join(base_file(&b.partition));
        let len = fs::metadata(&p).map(|m| m.len()).unwrap_or(0);
        if len != b.bytes {
            return Err(EngineError::new(
                Code::ToolFailed,
                format!(
                    "{} couldn't be read back from the device ({len} of {} bytes); nothing was written",
                    b.partition, b.bytes
                ),
            )
            .hint("Check the cable and that the device is still in its flashing mode, then try again.")
            .into());
        }
        let want = entry_hash(entries, b.index)?;
        if util::sha256_file(&p, |_, _| {})? != want {
            differ.push(b.partition.clone());
        }
    }
    if differ.is_empty() {
        return Ok(());
    }
    Err(EngineError::new(
        Code::FullInstallNeeded,
        format!(
            "the device's {} {} not match this firmware, so it doesn't run the base this update needs; nothing was written",
            differ.join(", "),
            if differ.len() == 1 { "does" } else { "do" }
        ),
    )
    .hint("This device doesn't run a matching Thimsy or GammaOS build, so it can't be updated. Use a full install instead (it erases the device).")
    .into())
}

/// Compares what `spd_dump` read of `parts` into the run's folder with
/// their images: the ones that differ, and the ones that couldn't be read
/// in full. The files are removed.
fn compare_read_back(
    parts: &[Write],
    run_dir: &Path,
    entries: &[job::EntryHash],
) -> (Vec<Write>, Vec<Write>) {
    let (mut differ, mut unread) = (Vec::new(), Vec::new());
    for w in parts {
        let path = run_dir.join(base_file(&w.partition));
        let whole = fs::metadata(&path).is_ok_and(|m| m.len() == w.bytes);
        let sha = util::sha256_file(&path, |_, _| {}).ok().filter(|_| whole);
        match (sha, entry_hash(entries, w.index)) {
            (Some(sha), Ok(want)) if sha == want => {}
            (Some(_), Ok(_)) => differ.push(w.clone()),
            _ => unread.push(w.clone()),
        }
        let _ = fs::remove_file(&path);
    }
    (differ, unread)
}

fn entry_hash(entries: &[job::EntryHash], index: usize) -> Result<&str> {
    entries
        .iter()
        .find(|e| e.index == index)
        .map(|e| e.sha256.as_str())
        .with_context(|| format!("no checksum for PAC entry {index}"))
}

/// What the Windows `spd_dump` said while it waited for the device: it
/// opens it through Unisoc's own driver (its serial port) or WinUSB, and
/// while it waits says when the device has a driver it can't use, when
/// the port is in use, and why libusb couldn't open it otherwise.
#[derive(Debug, Default, Clone, PartialEq)]
pub struct SpdConnect {
    /// The driver the device has that spd_dump can't use (`usbser Ports
    /// COM5`, `no driver USB problem 28`).
    pub other_driver: Option<String>,
    /// The device's serial port is open in another program (`COM5`).
    pub port_busy: Option<String>,
    /// The device was there, but libusb couldn't open it: what spd_dump
    /// said.
    pub unusable: Option<String>,
}

impl SpdConnect {
    /// Takes in one line; returns the unusable driver it reports, if any.
    pub fn line(&mut self, line: &str) -> Option<String> {
        let l = line.trim();
        if l.starts_with("connected through ") {
            // Opened after all: whatever failed before doesn't matter.
            *self = SpdConnect::default();
        } else if l.starts_with("Windows has: ") {
            // What Windows has for the device changed: what spd_dump said
            // about the driver and its port before no longer holds (it
            // says it again, right after, if it still does).
            self.other_driver = None;
            self.port_busy = None;
            self.unusable = None;
        } else if let Some(found) = l
            .strip_prefix("download mode uses another driver (")
            .and_then(|r| r.rsplit_once("), not WinUSB"))
        {
            self.other_driver = Some(found.0.to_string());
            return self.other_driver.clone();
        } else if let Some(port) = l
            .strip_prefix("serial port ")
            .and_then(|r| r.strip_suffix(" is in use by another program"))
        {
            self.port_busy = Some(port.to_string());
        } else if l.starts_with("download mode is connected, but libusb can't open it") {
            self.unusable = Some(l.to_string());
        }
        None
    }
}

/// Windows, while waiting for the device: what to do after a line, given
/// what spd_dump said so far (`seen`) and the unusable driver this line
/// reported (`found`).
#[derive(Debug)]
pub enum WaitAction {
    /// Keep waiting.
    Wait,
    /// Stop: the device can't be used as it is.
    Stop(anyhow::Error),
}

pub fn windows_wait_action(seen: &SpdConnect, found: Option<&str>) -> WaitAction {
    // Another program holds the port: nothing else can open it.
    if seen.port_busy.is_some() {
        return WaitAction::Stop(windows_problem(seen).expect("port in use"));
    }
    // spd_dump reports no driver (or a problem) only once it has lasted.
    match found {
        // No driver and no problem yet: Windows may still be installing
        // one, and spd_dump finds the device once it has.
        Some(found) if found.starts_with("no driver") && !found.contains(" problem ") => {
            WaitAction::Wait
        }
        Some(_) => WaitAction::Stop(windows_problem(seen).expect("an unusable driver")),
        None => WaitAction::Wait,
    }
}

/// Whether what spd_dump reports the device has is the lack of a driver,
/// or a problem with one (`no driver USB problem 28`, `sprdvcom Ports COM5
/// problem 10`), rather than another driver.
pub fn no_working_driver(found: &str) -> bool {
    found.starts_with("no driver") || found.contains(" problem ")
}

/// What [`WindowsWait`] has the engine show.
#[derive(Debug, PartialEq)]
pub enum WaitEffect {
    Info(&'static str),
    /// The device's download-mode steps again.
    EnterDownloadMode,
}

/// Windows: following spd_dump's wait for the device, line by line, until
/// the device answers.
#[derive(Debug, Default)]
pub struct WindowsWait {
    /// What spd_dump said.
    pub seen: SpdConnect,
}

impl WindowsWait {
    /// One line from spd_dump; an error stops it.
    pub fn line(&mut self, line: &str) -> Result<Vec<WaitEffect>> {
        let found = self.seen.line(line);
        // Asked through Unisoc's driver both ways, without an answer: the
        // device must enter download mode again (spd_dump keeps waiting
        // and tries the next connection).
        if line.trim() == "the device didn't answer through Unisoc's driver; connect it again" {
            return Ok(vec![
                WaitEffect::Info("The device didn't answer; connect it again"),
                WaitEffect::EnterDownloadMode,
            ]);
        }
        match windows_wait_action(&self.seen, found.as_deref()) {
            WaitAction::Wait => Ok(Vec::new()),
            WaitAction::Stop(e) => Err(e),
        }
    }
}

/// Shows what [`WindowsWait`] asked for, with the device's first
/// download-mode `step`.
fn show_wait(rep: &Reporter, step: Option<&crate::catalog::Step>, effects: &[WaitEffect]) {
    for e in effects {
        match e {
            WaitEffect::Info(m) => rep.info(*m),
            WaitEffect::EnterDownloadMode => rep.prompt(
                "enter_download_mode",
                step.map_or("Connect the device in download mode", |s| s.title.as_str()),
                step.map_or("", |s| s.body.as_str()),
                None,
            ),
        }
    }
}

/// Windows: why the device, though connected in download mode, can't be
/// used (as far as spd_dump said), or None.
fn windows_problem(seen: &SpdConnect) -> Option<anyhow::Error> {
    // Another program holds the device: its COM port, or WinUSB itself.
    let held = seen.port_busy.clone().or_else(|| {
        seen.unusable
            .as_ref()
            .filter(|u| u.contains("LIBUSB_ERROR_ACCESS") || u.contains("LIBUSB_ERROR_BUSY"))
            .map(|u| u.to_string())
    });
    if let Some(what) = held {
        return Some(
            EngineError::new(
                Code::DeviceNotFound,
                format!("the device is connected in download mode, but another program is using it ({what}); nothing was written"),
            )
            .hint("Close every other program that talks to the device (such as Unisoc's UnlockBootloader or ResearchDownload), then try again.")
            .into(),
        );
    }
    if let Some(found) = seen
        .other_driver
        .as_ref()
        .filter(|f| f.contains(" problem "))
    {
        // A driver that didn't start (a cable or port problem, often).
        return Some(
            EngineError::new(
                Code::DeviceNotFound,
                format!("the device is connected in download mode, but its driver has a problem ({found}); nothing was written"),
            )
            .hint("Repeat the download-mode steps, then try again. If it still isn't found, unplug the cable, plug it into another USB port and try again.")
            .into(),
        );
    }
    let why = match (&seen.other_driver, &seen.unusable) {
        (Some(found), _) if no_working_driver(found) => {
            format!("Windows hasn't given it a driver ({found})")
        }
        (Some(found), _) => {
            return Some(
                crate::drivers::other_driver_error(
                    format!("the device is connected in download mode, but Windows gives it another driver ({found}) instead of Unisoc's or WinUSB; nothing was written"),
                    found,
                )
                .into(),
            );
        }
        (None, Some(why)) => format!("Windows gave it a driver the installer can't use ({why})"),
        _ => return None,
    };
    Some(
        EngineError::new(
            Code::DeviceNotFound,
            format!("the device is connected in download mode, but {why}; nothing was written"),
        )
        .hint("Repeat the download-mode steps, then try again. If it still isn't found, check in Device Manager that Unisoc download mode uses the SPRD U2S Diag driver.")
        .into(),
    )
}

/// The USB IDs `d` has in download mode (all of its IDs when the catalog
/// marks none as such).
fn download_mode_ids(d: &Device) -> Vec<(u16, u16)> {
    let usb = &d.identify.usb;
    let marked = usb.iter().any(|u| u.mode == "download");
    usb.iter()
        .filter(|u| !marked || u.mode == "download")
        .map(|u| (u.vid, u.pid))
        .collect()
}

/// Refuses to go on with more than one device in download mode: they all
/// have the same USB ID, `spd_dump` takes whichever answers first, and a
/// full install erases it. USB that can't be listed stops nothing.
fn only_one_device(d: &Device, rep: &Reporter) -> Result<()> {
    let ids = download_mode_ids(d);
    let connected = match crate::detect::scan_ids() {
        Ok(seen) => seen.iter().filter(|id| ids.contains(id)).count(),
        Err(e) => {
            rep.warn(format!(
                "couldn't check that only one device is in download mode: {e:#}"
            ));
            return Ok(());
        }
    };
    if connected < 2 {
        return Ok(());
    }
    Err(EngineError::new(
        Code::MoreThanOneDevice,
        format!("{connected} devices are connected in download mode, and the installer can't tell which one to install on; nothing was written"),
    )
    .hint("Unplug every device except the one you want to install on. Then repeat the download-mode steps and try again.")
    .into())
}

/// Before a run after one that stopped in the reads: the device is still
/// in download mode's loader there (with the same USB ID), which won't
/// start again. Waits, polling every `poll`, until it's gone (turned off)
/// and back in download mode, up to `timeout` for each. Fails when USB
/// can't be listed: a second run against the loader still running can't
/// work.
fn wait_for_restart(d: &Device, timeout: Duration, poll: Duration) -> Result<()> {
    let ids = download_mode_ids(d);
    let present = || crate::detect::scan_ids().map(|seen| seen.iter().any(|id| ids.contains(id)));
    // Gone, then back.
    for want in [false, true] {
        let start = Instant::now();
        loop {
            match present() {
                Ok(here) if here == want => break,
                Ok(_) => {}
                Err(e) => {
                    return Err(EngineError::new(
                        Code::DeviceNotFound,
                        format!("couldn't list USB devices to see {} restart ({e:#}); nothing was written", d.name),
                    )
                    .hint("The installer couldn't check for the device; restart the device in download mode and try again.")
                    .into());
                }
            }
            if start.elapsed() >= timeout {
                return Err(if want {
                    EngineError::new(
                        Code::DeviceNotFound,
                        format!("{} didn't come back in download mode; nothing was written", d.name),
                    )
                    .hint("Repeat the download-mode steps, then try again.")
                } else {
                    EngineError::new(
                        Code::DeviceNotFound,
                        format!("{} stayed in download mode's loader instead of restarting; nothing was written", d.name),
                    )
                    .hint("Hold the power button to turn the device off, then connect it in download mode.")
                }
                .into());
            }
            std::thread::sleep(poll);
        }
    }
    Ok(())
}

/// spd_dump exited without the device ever answering. `no_usb_rule`: the
/// driver step found no USB rule for it on Linux. `spd_dump` can't tell a
/// device it may not open from one that isn't there, and the device leaves
/// download mode by itself within seconds, so it's usually gone by now.
/// Then the rule may be what's missing, or the player never got into
/// download mode (and a rule the engine can't read counts as missing too):
/// the hint names both.
fn not_connected(
    d: &Device,
    host: Host,
    seen: &SpdConnect,
    no_usb_rule: bool,
    e: anyhow::Error,
) -> anyhow::Error {
    let detail = format!("{e:#}");
    if host == Host::Windows {
        if let Some(e) = windows_problem(seen) {
            return e;
        }
    }
    let present = crate::detect::scan_ids()
        .unwrap_or_default()
        .iter()
        .any(|(vid, pid)| {
            d.identify
                .usb
                .iter()
                .any(|u| u.vid == *vid && u.pid == *pid)
        });
    if host == Host::Linux && present {
        return EngineError::new(
            Code::DeviceNotFound,
            format!("the device is connected in download mode, but this computer didn't let the installer open it ({detail}); nothing was written"),
        )
        .hint("Linux doesn't give the installer access to the device's USB connection yet. Set up USB access (it asks for your password once), then try again.")
        .into();
    }
    if host == Host::Linux && no_usb_rule {
        return EngineError::new(
            Code::DeviceNotFound,
            format!("the device never answered in download mode ({detail}), and no USB rule that gives this user access to it was found; nothing was written"),
        )
        .hint("Linux doesn't give the installer access to the device's USB connection yet. Set up USB access (it asks for your password once), then try again.")
        .and_hint("Repeat the download-mode steps and keep holding the button until installing starts, then try again.")
        .into();
    }
    let err = EngineError::new(
        Code::DeviceNotFound,
        format!("the device never answered in download mode ({detail}); nothing was written"),
    );
    if host == Host::Windows {
        err.hint("Repeat the download-mode steps, then try again. If it still isn't found, unplug the cable, plug it into another USB port and try again.")
            .into()
    } else {
        err.hint("Repeat the download-mode steps and keep holding the button until installing starts, then try again.")
            .into()
    }
}

/// The answer when the image isn't the file the build recorded any more.
fn image_changed(rec: &JobRecord, found: &str, recorded: &str) -> anyhow::Error {
    EngineError::new(
        Code::HashMismatch,
        format!(
            "{} changed since it was built ({found}; expected {recorded})",
            rec.image.display()
        ),
    )
    .hint("Build again; report it if it persists.")
    .into()
}

/// The image is there, at the size it was built with. Looked at before the
/// PAC is read: one cut short (a workspace copied to a drive that was full)
/// would be told as a fault inside the firmware.
fn check_size(rec: &JobRecord) -> Result<()> {
    let len = fs::metadata(&rec.image)
        .with_context(|| format!("{} is missing", rec.image.display()))?
        .len();
    if len != rec.bytes {
        return Err(image_changed(
            rec,
            &format!("{len} bytes"),
            &format!("{} bytes", rec.bytes),
        ));
    }
    Ok(())
}

/// The image must be exactly the one the build produced. Returns each data
/// entry's sha256, read in the same pass.
fn verify_image(rec: &JobRecord, rep: &Reporter) -> Result<Vec<job::EntryHash>> {
    check_size(rec)?;
    let (sha, entries) = job::hash_image(&rec.image, &mut |d, t| {
        rep.progress("Checking the image", d, t)
    })?;
    if sha != rec.sha256 {
        return Err(image_changed(
            rec,
            &format!("sha256 {sha}"),
            &format!("sha256 {}", rec.sha256),
        ));
    }
    if !rec.entries.is_empty() && rec.entries != entries {
        return Err(EngineError::new(
            Code::HashMismatch,
            format!(
                "the partition checksums in {}'s job.json don't match the image",
                rec.image.display()
            ),
        )
        .hint("Build again; report it if it persists.")
        .into());
    }
    Ok(entries)
}

/// Readies `flash/` for the image with this sha256: files unpacked from
/// another image (or by an engine that kept no record) are removed first.
fn prepare_flash_dir(flash_dir: &Path, sha256: &str) -> Result<()> {
    let stamp = flash_dir.join(STAMP);
    let same = fs::read_to_string(&stamp).is_ok_and(|s| s.trim() == sha256);
    if !same && flash_dir.exists() {
        fs::remove_dir_all(flash_dir)
            .with_context(|| format!("removing old files in {}", flash_dir.display()))?;
    }
    fs::create_dir_all(flash_dir)?;
    if !same {
        util::write_atomic(&stamp, sha256.as_bytes())?;
    }
    Ok(())
}

/// Name of a new folder for one run's backups: `run-<UTC time>`.
fn backup_run_name() -> String {
    let secs = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |d| d.as_secs());
    format!("run-{}", util::utc_stamp(secs))
}

/// Creates a new, empty folder in `<job>/backup` for one run's backups
/// (`run-<UTC time>`, `-1`, `-2`... if taken): `spd_dump` reads straight
/// into it, outside the scratch folder, so nothing ever has to move,
/// replace or delete a backup.
fn new_backup_run(backup_root: &Path, suffix: &str) -> Result<PathBuf> {
    fs::create_dir_all(backup_root)
        .with_context(|| format!("creating {}", backup_root.display()))?;
    let base = format!("{}{suffix}", backup_run_name());
    for i in 0..1000 {
        let name = if i == 0 {
            base.clone()
        } else {
            format!("{base}-{i}")
        };
        let dir = backup_root.join(name);
        match fs::create_dir(&dir) {
            Ok(()) => return Ok(dir),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => {
                return Err(e).with_context(|| format!("creating {}", dir.display()));
            }
        }
    }
    bail!("no free backup folder name in {}", backup_root.display())
}

/// Backups an earlier engine version read into `<job>/flash/backup` and
/// didn't get to move are moved into a new `<job>/backup/run-…-recovered`
/// before anything clears the scratch folder. Fails (and the caller must
/// then leave `flash/` alone) if one can't be moved.
pub(crate) fn rescue_old_backups(job_dir: &Path) -> Result<()> {
    let old = job_dir.join("flash").join("backup");
    if !old.is_dir() {
        return Ok(());
    }
    // One that can't be listed would be deleted with the scratch folder.
    let listing = || format!("listing the unsaved backups in {}", old.display());
    let mut files = Vec::new();
    for e in fs::read_dir(&old).with_context(listing)? {
        files.push(e.with_context(listing)?.path());
    }
    if files.is_empty() {
        let _ = fs::remove_dir(&old);
        return Ok(());
    }
    let to = new_backup_run(&job_dir.join("backup"), "-recovered")?;
    for f in files {
        let name = f.file_name().context("backup without a name")?;
        fs::rename(&f, to.join(name)).with_context(|| {
            format!(
                "moving the unsaved backup {} to {}",
                f.display(),
                to.display()
            )
        })?;
    }
    let _ = fs::remove_dir(&old);
    Ok(())
}

/// The backups of this run: each must have been read at the partition's
/// full size before anything is confirmed.
fn check_backups(plan: &SpdPlan, run_dir: &Path) -> Result<()> {
    for b in &plan.backups {
        let p = run_dir.join(format!("{}.img", b.partition));
        let len = fs::metadata(&p).map(|m| m.len()).unwrap_or(0);
        if len != b.bytes {
            return Err(EngineError::new(
                Code::ToolFailed,
                format!(
                    "the backup of {} is incomplete ({len} of {} bytes); nothing was written",
                    b.partition, b.bytes
                ),
            )
            .hint("Check the cable and that the device is still in its flashing mode, then try again.")
            .into());
        }
    }
    Ok(())
}

/// Makes the backups last, before anything is confirmed: each is flushed to
/// the drive, read back and listed with its sha256 in [BACKUP_SUMS]. One
/// that can't be read back is no backup, so that stops the run; the rest is
/// only told, as the partitions backed up are never written.
fn seal_backups(plan: &SpdPlan, run_dir: &Path, rep: &Reporter) -> Result<()> {
    let mut sums = String::new();
    for b in &plan.backups {
        let name = format!("{}.img", b.partition);
        let p = run_dir.join(&name);
        // Windows flushes only a file opened for writing.
        let flushed = fs::OpenOptions::new()
            .write(true)
            .open(&p)
            .and_then(|f| f.sync_all());
        if let Err(e) = flushed {
            rep.warn(format!("couldn't flush {} to the drive: {e}", p.display()));
        }
        let sha = util::sha256_file(&p, |_, _| {}).map_err(|e| {
            EngineError::new(
                Code::ToolFailed,
                format!(
                    "the backup of {} can't be read back ({e:#}); nothing was written",
                    b.partition
                ),
            )
            .hint("The drive the workspace is on may be failing. Choose a workspace on another drive and build again.")
        })?;
        sums.push_str(&format!("{sha}  {name}\n"));
        if is_blank(&p).unwrap_or(false) {
            rep.warn(format!(
                "{} is blank on the device (every byte is the same), so its backup holds nothing; keep any older backup",
                b.partition
            ));
        }
    }
    if let Err(e) = util::write_atomic(&run_dir.join(BACKUP_SUMS), sums.as_bytes()) {
        rep.warn(format!("couldn't record the backups' checksums: {e:#}"));
    }
    Ok(())
}

/// Whether every byte of a file is the same. Real data shows in the first
/// read.
fn is_blank(path: &Path) -> std::io::Result<bool> {
    let mut f = fs::File::open(path)?;
    let mut buf = vec![0u8; util::CHUNK];
    let mut first = None;
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 {
            return Ok(true);
        }
        let same = *first.get_or_insert(buf[0]);
        if buf[..n].iter().any(|b| *b != same) {
            return Ok(false);
        }
    }
}

/// After the run: what's missing or wrong in its backups. A file of the
/// wrong size gets `.incomplete` added (never over an existing file).
fn finish_backups(plan: &SpdPlan, run_dir: &Path) -> Vec<String> {
    let mut problems = Vec::new();
    for b in &plan.backups {
        let p = run_dir.join(format!("{}.img", b.partition));
        let Ok(meta) = fs::metadata(&p) else {
            problems.push(format!("{} wasn't read", b.partition));
            continue;
        };
        if meta.len() != b.bytes {
            problems.push(format!(
                "{} is {} bytes, expected {}",
                b.partition,
                meta.len(),
                b.bytes
            ));
            let to = run_dir.join(format!("{}.img.incomplete", b.partition));
            if !to.exists() {
                let _ = fs::rename(&p, &to);
            }
        }
    }
    problems
}

/// Lines `spd_dump` prints only once it's writing or erasing.
const WRITE_LINES: &[&str] = &[
    "load_partition",
    "erase_partition",
    "write_partition",
    "writing:",
];

/// How far `spd_dump` has got, from one line of its output. `done` and
/// `total` count the bytes of every planned read and write (reads first),
/// so one progress bar covers the whole run.
#[derive(Debug, PartialEq)]
pub enum SpdProgress {
    /// The partition just written, or being written, and whether it's
    /// finished.
    Write {
        partition: String,
        done: u64,
        total: u64,
        finished: bool,
    },
    /// The partition being read: a backup, or (update mode) a base image
    /// to compare.
    Read {
        partition: String,
        backup: bool,
        done: u64,
        total: u64,
    },
    /// The partition being read back after it was written. `done` and
    /// `total` count only these reads.
    ReadBack {
        partition: String,
        done: u64,
        total: u64,
    },
}

/// Follows `spd_dump`'s output while it flashes: progress, and the signs
/// that a write went wrong or ran without being confirmed.
pub struct SpdWatch {
    /// Planned (partition, bytes), and whether it was written completely.
    writes: Vec<(String, u64, bool)>,
    written: u64,
    total: u64,
    /// Planned reads (partition, bytes, a backup), and whether finished.
    /// Progress only: the files read are checked themselves.
    reads: Vec<(String, u64, bool, bool)>,
    read: u64,
    read_total: u64,
    /// A read ended short.
    short_read: bool,
    /// Once everything is written: what's being read back (partition,
    /// bytes), and whether finished. A read that fails then is no reason
    /// to stop: nothing is being written any more.
    reading_back: Option<Vec<(String, u64, bool)>>,
}

impl SpdWatch {
    pub fn new(plan: &SpdPlan) -> SpdWatch {
        let reads: Vec<(String, u64, bool, bool)> = plan
            .backups
            .iter()
            .map(|b| (b.partition.clone(), b.bytes, true, false))
            .chain(
                plan.base
                    .iter()
                    .map(|b| (b.partition.clone(), b.bytes, false, false)),
            )
            .collect();
        SpdWatch {
            writes: plan
                .writes
                .iter()
                .map(|w| (w.partition.clone(), w.bytes, false))
                .collect(),
            written: 0,
            total: plan.writes.iter().map(|w| w.bytes).sum(),
            read: 0,
            read_total: reads.iter().map(|r| r.1).sum(),
            reads,
            short_read: false,
            reading_back: None,
        }
    }

    /// Everything is written: from now on `spd_dump` reads these back.
    fn read_back(&mut self, parts: &[Write]) {
        let parts = parts.iter().map(|w| (w.partition.clone(), w.bytes, false));
        self.reading_back = Some(parts.collect());
    }

    /// Progress of a read after the writes: the same lines as before them.
    fn read_back_line(&mut self, l: &str) -> Option<SpdProgress> {
        let parts = self.reading_back.as_mut()?;
        let (name, now) = if let Some(rest) = l.strip_prefix("reading:") {
            let (name, rest) = rest.split_once(',')?;
            (name, Some(pac::parse_num(rest.split(" of ").next()?)?))
        } else {
            let rest = l.strip_prefix("dump_partition:")?;
            (rest.split(['+', ',']).next()?, None)
        };
        let i = parts
            .iter()
            .position(|p| !p.2 && p.0.eq_ignore_ascii_case(name.trim()))?;
        // The ones before it have ended, whole or not.
        let before: u64 = parts[..i].iter().map(|p| p.1).sum();
        let done = before + now.map_or(parts[i].1, |n| n.min(parts[i].1));
        parts[i].2 = now.is_none();
        Some(SpdProgress::ReadBack {
            partition: parts[i].0.clone(),
            done,
            total: parts.iter().map(|p| p.1).sum(),
        })
    }

    /// Whether a planned read ended short or never finished: when the run
    /// stops before the device was checked, a slower run may get through.
    pub fn read_trouble(&self) -> bool {
        self.short_read || self.reads.iter().any(|r| !r.3)
    }

    /// Progress of a read: "reading: prodnv, 0x200000 of 0x4000000" while
    /// it runs, "dump_partition: prodnv+0x0, target: 0x4000000, read:
    /// 0x4000000" when it ends.
    fn read_line(&mut self, l: &str) -> Option<SpdProgress> {
        let (name, done) = if let Some(rest) = l.strip_prefix("reading:") {
            let mut it = rest.split(',');
            let name = it.next().unwrap_or_default().trim();
            let done = it
                .next()
                .and_then(|r| r.split(" of ").next())
                .and_then(pac::parse_num)?;
            (name, Some(done))
        } else {
            let rest = l.strip_prefix("dump_partition:")?;
            (
                rest.split(['+', ',']).next().unwrap_or_default().trim(),
                None,
            )
        };
        let r = self
            .reads
            .iter_mut()
            .find(|r| !r.3 && r.0.eq_ignore_ascii_case(name))?;
        let done = match done {
            Some(d) => self.read + d.min(r.1),
            None => {
                // What was read, even if short (the files are checked).
                let got = l
                    .rsplit_once("read:")
                    .and_then(|(_, n)| pac::parse_num(n.trim()))
                    .unwrap_or(r.1);
                r.3 = true;
                self.short_read |= got < r.1;
                self.read += got.min(r.1);
                self.read
            }
        };
        Some(SpdProgress::Read {
            partition: r.0.clone(),
            backup: r.2,
            done,
            total: self.read_total + self.total,
        })
    }

    /// Reads one output line. `checked`: whether the device's partition
    /// table has been checked (the first answer approved). Returns how far
    /// the reads or writes have got; fails when the run must stop at once.
    pub fn line(&mut self, line: &str, checked: bool) -> Result<Option<SpdProgress>> {
        let l = line.trim();
        if self.reading_back.is_some() {
            return Ok(self.read_back_line(l));
        }
        if l.contains("unexpected response") {
            return Err(write_failed(format!(
                "spd_dump got an unexpected response from the device ({l})"
            )));
        }
        if !checked && WRITE_LINES.iter().any(|w| l.starts_with(w)) {
            return Err(EngineError::new(
                Code::ToolFailed,
                format!("spd_dump wrote to the device without asking first, before its partition table was checked ({l})"),
            )
            .hint("Reinstall Thimsy Installer: its flashing tool isn't the version it expects.")
            .into());
        }
        if l.starts_with("reading:") || l.starts_with("dump_partition:") {
            return Ok(self.read_line(l));
        }
        // "writing: super, 0x8000000 of 0x15e000000": how far a write has
        // got (progress only; a partition counts once it's finished).
        if let Some(rest) = l.strip_prefix("writing:") {
            let mut it = rest.split(',');
            let name = it.next().unwrap_or_default().trim();
            let done = it
                .next()
                .and_then(|r| r.split(" of ").next())
                .and_then(pac::parse_num);
            let Some(w) = self
                .writes
                .iter()
                .find(|(n, _, _)| n.eq_ignore_ascii_case(name))
            else {
                return Ok(None);
            };
            return Ok(match done {
                Some(d) if !w.2 => Some(SpdProgress::Write {
                    partition: name.to_string(),
                    done: self.read_total + self.written + d.min(w.1),
                    total: self.read_total + self.total,
                    finished: false,
                }),
                _ => None,
            });
        }
        let Some(rest) = l.strip_prefix("load_partition:") else {
            return Ok(None);
        };
        // "load_partition: super, target: 0x..., written: 0x..."
        let fields: Vec<&str> = rest.split(',').map(str::trim).collect();
        let num = |key: &str| {
            fields
                .iter()
                .find_map(|f| f.strip_prefix(key))
                .and_then(|v| pac::parse_num(v.trim()))
        };
        let name = fields.first().copied().unwrap_or_default();
        let (Some(target), Some(written)) = (num("target:"), num("written:")) else {
            return Err(write_failed(format!(
                "spd_dump's report can't be read ({l})"
            )));
        };
        let Some(w) = self
            .writes
            .iter_mut()
            .find(|(n, _, _)| n.eq_ignore_ascii_case(name))
        else {
            return Err(write_failed(format!(
                "spd_dump wrote {name}, which isn't in the plan"
            )));
        };
        if written != target {
            return Err(write_failed(format!(
                "writing {name} stopped after {written} of {target} bytes"
            )));
        }
        if target != w.1 {
            return Err(write_failed(format!(
                "spd_dump wrote {target} bytes to {name}; its image is {} bytes",
                w.1
            )));
        }
        if !w.2 {
            w.2 = true;
            self.written += target;
        }
        Ok(Some(SpdProgress::Write {
            partition: name.to_string(),
            done: self.read_total + self.written,
            total: self.read_total + self.total,
            finished: true,
        }))
    }

    /// Once `spd_dump` has finished: every planned write must have been
    /// reported complete.
    pub fn finish(&self) -> Result<()> {
        let missing: Vec<&str> = self
            .writes
            .iter()
            .filter(|w| !w.2)
            .map(|w| w.0.as_str())
            .collect();
        if missing.is_empty() {
            return Ok(());
        }
        Err(write_failed(format!(
            "spd_dump finished without reporting a complete write of {}",
            missing.join(", ")
        )))
    }
}

fn write_failed(message: String) -> anyhow::Error {
    EngineError::new(Code::ToolFailed, message)
        .hint("Check the cable and that the device is still in its flashing mode, then try again.")
        .into()
}

/// A real flash installs only an image the build checked against its
/// package's reference sha256, not just whatever job.json describes.
fn check_reference(rec: &JobRecord) -> Result<()> {
    let want = rec.reference_sha256.as_deref();
    if rec.matches_reference == Some(true)
        && want.is_some_and(|w| w.eq_ignore_ascii_case(&rec.sha256))
    {
        return Ok(());
    }
    Err(EngineError::new(
        Code::HashMismatch,
        format!(
            "this build (sha256 {}) isn't the {} image its package names (sha256 {})",
            rec.sha256,
            rec.profile,
            want.unwrap_or("none")
        ),
    )
    .hint("This version of the installer expects a different build. Build again, then install.")
    .into())
}

#[derive(Debug, Serialize)]
pub struct FlashResult {
    pub backup: Option<PathBuf>,
    /// The partitions whose backup holds nothing: every byte the device
    /// gave is the same. An older backup may be the only real one.
    pub blank_backups: Vec<String>,
    /// Whether the device was restarted: false when everything was written,
    /// but `spd_dump` ended before that, so the user restarts it by hand.
    /// None on a dry run.
    pub restarted: Option<bool>,
    /// Whether what was written was read back and is right: false when it
    /// couldn't be read. None on a dry run, or when the recipe reads
    /// nothing back.
    pub verified: Option<bool>,
    pub commands: Vec<String>,
}

/// Kept in `flash/`: what was last checked there (by `prepare` or an
/// install), the image and each unpacked file with its size and
/// modification time. A later run trusts a check only while the file is
/// unchanged; anything else is read and checked again.
pub const PREPARED: &str = "prepared.json";

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
struct FileStamp {
    size: u64,
    modified_ns: u64,
}

impl FileStamp {
    fn of(path: &Path) -> Option<FileStamp> {
        let m = fs::metadata(path).ok()?;
        let t = m
            .modified()
            .ok()?
            .duration_since(std::time::UNIX_EPOCH)
            .ok()?;
        Some(FileStamp {
            size: m.len(),
            modified_ns: u64::try_from(t.as_nanos()).ok()?,
        })
    }
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
struct Prepared {
    image_sha256: String,
    image: Option<FileStamp>,
    entries: Vec<job::EntryHash>,
    /// Unpacked file → (its stamp when checked, its sha256).
    files: BTreeMap<String, (FileStamp, String)>,
}

/// The record in `flash_dir`, if it is for the image with this sha256.
fn load_prepared(flash_dir: &Path, sha256: &str) -> Prepared {
    fs::read(flash_dir.join(PREPARED))
        .ok()
        .and_then(|b| serde_json::from_slice::<Prepared>(&b).ok())
        .filter(|p| p.image_sha256 == sha256)
        .unwrap_or_default()
}

/// [verify_image], skipped when the image is unchanged since it was last
/// checked in full.
fn check_image(rec: &JobRecord, prev: &Prepared, rep: &Reporter) -> Result<Vec<job::EntryHash>> {
    let stamp = FileStamp::of(&rec.image);
    let unchanged = stamp.is_some()
        && prev.image == stamp
        && stamp.is_some_and(|s| s.size == rec.bytes)
        && prev.image_sha256 == rec.sha256
        && !prev.entries.is_empty()
        && (rec.entries.is_empty() || rec.entries == prev.entries);
    if unchanged {
        rep.info("The image is unchanged since it was checked");
        return Ok(prev.entries.clone());
    }
    verify_image(rec, rep)
}

/// A file `spd_dump` will read, as [ready_files] checked it.
struct ReadyFile {
    name: String,
    sha256: String,
    /// None when the drive gave no usable size and time.
    stamp: Option<FileStamp>,
}

/// Just before the first write is confirmed: the files are still the ones
/// [ready_files] checked. The device may have been waited for since, for
/// minutes. One written to in the meantime is read again.
fn check_ready(ready: &[ReadyFile], flash_dir: &Path) -> Result<()> {
    for f in ready {
        let path = flash_dir.join(&f.name);
        let now = FileStamp::of(&path);
        if now.is_some() && now == f.stamp {
            continue;
        }
        if !util::sha256_file(&path, |_, _| {}).is_ok_and(|sha| sha == f.sha256) {
            return Err(EngineError::new(
                Code::HashMismatch,
                format!(
                    "{} changed after the installer checked it (another program may have written to it); nothing was written. Install again: it's unpacked again first",
                    f.name
                ),
            )
            .into());
        }
    }
    Ok(())
}

/// Unpacks every file `spd_dump` will read into `flash_dir` and checks each
/// against its PAC entry (one that doesn't match is unpacked again, once).
/// `reads` is what the run will also read from the device, for the space
/// check. Records what was checked in [PREPARED], and returns it.
#[allow(clippy::too_many_arguments)]
fn ready_files(
    rec: &JobRecord,
    p: &Pac,
    plan: &SpdPlan,
    flash_dir: &Path,
    job_dir: &Path,
    entries: &[job::EntryHash],
    reads: u64,
    rep: &Reporter,
) -> Result<Vec<ReadyFile>> {
    // Writes before the space check below: a drive with no room at all fails here.
    prepare_flash_dir(flash_dir, &rec.sha256).map_err(|e| job::told_if_full(e, job_dir))?;
    let prev = load_prepared(flash_dir, &rec.sha256);
    // An earlier engine read the device's table into the scratch folder.
    let _ = fs::remove_file(flash_dir.join(DEVICE_PARTITIONS));
    // (file name, PAC entry) for everything spd_dump reads.
    let mut files: Vec<(String, &pac::Entry)> = Vec::new();
    for l in &plan.fdl {
        files.push((file_for(&l.id), &p.entries[l.index]));
    }
    for w in &plan.writes {
        files.push((file_for(&w.partition), &p.entries[w.index]));
    }
    let missing: u64 = files
        .iter()
        .filter(|(n, e)| !fs::metadata(flash_dir.join(n)).is_ok_and(|m| m.len() == e.size))
        .map(|(_, e)| e.size)
        .sum();
    let need = missing + missing / 20 + reads;
    let free = crate::disk::probe(job_dir)
        .map_err(|e| {
            EngineError::new(
                Code::BadInput,
                format!("the free space in {} couldn't be checked ({e})", job_dir.display()),
            )
            .hint("The free space on this drive couldn't be checked. Choose another folder for the workspace.")
        })?
        .free;
    if free < need {
        return Err(job::not_enough_space(job_dir, need, free));
    }
    let total: u64 = files.iter().map(|(_, e)| e.size).sum();
    let mut done = 0;
    let unpack = |name: &str, e: &pac::Entry, done: u64| -> Result<()> {
        tools::app_still_there("stopped before unpacking the next partition")?;
        // Complete-looking only once fully written.
        let part = flash_dir.join(format!("{name}.part"));
        if let Err(err) = p.extract(e, &part, &mut |n| {
            rep.progress("Preparing partitions", done + n, total)
        }) {
            // Its room is needed: the next try's space check doesn't count
            // an unfinished file as done.
            let _ = fs::remove_file(&part);
            return Err(job::told_if_full(err, job_dir));
        }
        fs::rename(&part, flash_dir.join(name))?;
        Ok(())
    };
    for (name, e) in &files {
        if !fs::metadata(flash_dir.join(name)).is_ok_and(|m| m.len() == e.size) {
            unpack(name, e, done)?;
        }
        done += e.size;
    }
    // Every file spd_dump will write must be exactly its PAC entry, however
    // it got there: checked now, or unchanged since it was checked.
    let mut record = Prepared {
        image_sha256: rec.sha256.clone(),
        image: FileStamp::of(&rec.image),
        entries: entries.to_vec(),
        // Earlier checks of files this run doesn't use (the other mode's)
        // still hold while those files are unchanged.
        files: prev
            .files
            .iter()
            .filter(|(n, (s, _))| FileStamp::of(&flash_dir.join(n)) == Some(*s))
            .map(|(n, v)| (n.clone(), v.clone()))
            .collect(),
    };
    let mut ready = Vec::new();
    let mut checked_bytes = 0;
    for (name, e) in &files {
        let want = entry_hash(entries, e.index)?;
        let path = flash_dir.join(name);
        let trusted = record
            .files
            .get(name)
            .is_some_and(|(s, sha)| sha == want && FileStamp::of(&path) == Some(*s));
        if !trusted {
            let hash = |path: &Path, at: u64| {
                util::sha256_file(path, |d, _| {
                    rep.progress("Checking the partitions", at + d, total)
                })
            };
            if hash(&path, checked_bytes)? != want {
                rep.warn(format!(
                    "{name} doesn't match the image; unpacking it again"
                ));
                // Its room is needed: the space check counted it as done.
                let _ = fs::remove_file(&path);
                unpack(name, e, 0)?;
                if hash(&path, checked_bytes)? != want {
                    return Err(EngineError::new(
                        Code::HashMismatch,
                        format!("{name} still doesn't match the image after unpacking it again; nothing was written"),
                    )
                    .hint("The drive the workspace is on may be failing. Choose a workspace on another drive and build again.")
                    .into());
                }
            }
            match FileStamp::of(&path) {
                Some(s) => {
                    record.files.insert(name.clone(), (s, want.to_string()));
                }
                None => {
                    record.files.remove(name);
                }
            }
        }
        ready.push(ReadyFile {
            name: name.clone(),
            sha256: want.to_string(),
            stamp: record.files.get(name).map(|(s, _)| *s),
        });
        checked_bytes += e.size;
        rep.progress("Checking the partitions", checked_bytes, total);
    }
    if let Err(e) = serde_json::to_vec(&record)
        .map_err(anyhow::Error::from)
        .and_then(|b| util::write_atomic(&flash_dir.join(PREPARED), &b))
    {
        // Only means the next run checks everything again.
        rep.warn(format!("couldn't record the checked files: {e:#}"));
    }
    Ok(ready)
}

/// The job, its device and the plan for `mode`: shared by [prepare] and
/// [flash].
fn load_for(
    cat: &Catalog,
    job_dir: &Path,
    mode: Mode,
    rep: &Reporter,
) -> Result<(JobRecord, Pac, SpdPlan)> {
    let rec: JobRecord = job::load_job(job_dir)?;
    if rec.catalog != cat.root.version {
        rep.warn(format!(
            "This build was made with catalog {}; the installer now has catalog {}. Build again if the device's recipe changed.",
            rec.catalog, cat.root.version
        ));
    }
    let d = cat.device(&rec.device)?;
    let f = d.flash.as_ref().context("device has no flash recipe")?;
    if f.method != "spd" {
        return Err(EngineError::new(
            Code::UnsupportedHost,
            format!(
                "flashing method {} isn't available in this version",
                f.method
            ),
        )
        .into());
    }
    check_size(&rec)?;
    let p = Pac::open(&rec.image)?;
    let plan = spd_plan(d, &p, mode)?;
    Ok((rec, p, plan))
}

#[derive(Debug, Serialize)]
pub struct PrepareResult {
    /// Files ready in the job's `flash` folder.
    pub files: usize,
    pub bytes: u64,
}

/// Gets a finished build ready to install in `mode`, without a device:
/// checks the image, then unpacks and checks every partition the install
/// will write. An install soon after skips that work if nothing changed.
pub fn prepare(cat: &Catalog, job_dir: &Path, mode: Mode, rep: &Reporter) -> Result<PrepareResult> {
    rep.stage("check", "Checking the build");
    let (rec, p, plan) = load_for(cat, job_dir, mode, rep)?;
    let _lock = job::lock_workspace(&job::workspace_of(job_dir))?;
    check_reference(&rec)?;
    let flash_dir = job_dir.join("flash");
    let entries = check_image(&rec, &load_prepared(&flash_dir, &rec.sha256), rep)?;
    rep.stage("prepare", "Preparing the partitions");
    ready_files(&rec, &p, &plan, &flash_dir, job_dir, &entries, 0, rep)?;
    Ok(PrepareResult {
        files: plan.fdl.len() + plan.writes.len(),
        bytes: plan.writes.iter().map(|w| w.bytes).sum(),
    })
}

pub fn flash(cat: &Catalog, opts: &FlashOptions, rep: &Reporter) -> Result<FlashResult> {
    rep.stage("check", "Checking the build");
    let (rec, p, plan) = load_for(cat, &opts.job, opts.mode, rep)?;
    let d = cat.device(&rec.device)?;
    if let Err(e) = resolve::require_host(d, opts.host) {
        if !opts.dry_run {
            return Err(e);
        }
        rep.warn(format!("{e} (dry run continues)"));
    }
    let flash_dir = opts.job.join("flash");
    let backup_root = opts.job.join("backup");
    let run_name = backup_run_name();
    let inv = spd_invocation(d, &plan, &format!("../backup/{run_name}"), false);
    rep.info(format!(
        "{} partitions to write ({}), {} to back up, {} to erase, {} to compare",
        plan.writes.len(),
        crate::util::human_bytes(plan.writes.iter().map(|w| w.bytes).sum()),
        plan.backups.len(),
        plan.erases.len(),
        plan.base.len()
    ));
    if opts.dry_run {
        rep.info(format!("Dry run: {}", inv.display()));
        return Ok(FlashResult {
            backup: None,
            blank_backups: Vec::new(),
            restarted: None,
            verified: None,
            commands: vec![inv.display()],
        });
    }
    // One run at a time per workspace, for the whole flash.
    let _lock = job::lock_workspace(&job::workspace_of(&opts.job))?;
    only_one_device(d, rep)?;
    check_reference(&rec)?;
    let entries = check_image(&rec, &load_prepared(&flash_dir, &rec.sha256), rep)?;

    rep.stage("driver", "Checking the USB driver");
    let no_usb_rule = crate::drivers::ensure_for_flash(d, opts.host, rep)?;

    rep.stage("prepare", "Preparing the partitions");
    rescue_old_backups(&opts.job)?;
    // Folders of runs stopped before they read anything (only empty ones
    // can be removed this way).
    for e in fs::read_dir(&backup_root).into_iter().flatten().flatten() {
        if e.file_name().to_string_lossy().starts_with("run-") {
            let _ = fs::remove_dir(e.path());
        }
    }
    let reads: u64 = plan.backups.iter().chain(&plan.base).map(|b| b.bytes).sum();
    let ready = ready_files(&rec, &p, &plan, &flash_dir, &opts.job, &entries, reads, rep)?;
    // The device's own button steps, translated with its name filled in.
    let step = crate::resolve::trs(&d.guides.download_mode, &d.name)
        .into_iter()
        .next();
    let mut slow_reads = false;
    let (run_dir, inv, installed) = loop {
        let run_dir = new_backup_run(&backup_root, "")?;
        let inv = spd_invocation(d, &plan, &run_arg(&run_dir), slow_reads);
        if slow_reads {
            rep.stage("wait_device", "Connect the device in download mode again");
        } else {
            rep.stage("wait_device", "Connect the device in download mode");
        }
        rep.prompt(
            "enter_download_mode",
            step.as_ref()
                .map_or("Connect the device in download mode", |s| s.title.as_str()),
            step.as_ref().map_or("", |s| s.body.as_str()),
            None,
        );
        if slow_reads {
            let f = d.flash.as_ref().context("device has no flash recipe")?;
            let wait = Duration::from_secs(f.wait_seconds.into());
            if let Err(e) = wait_for_restart(d, wait, RESTART_POLL) {
                let _ = fs::remove_dir(&run_dir);
                return Err(e);
            }
        }
        let run = SpdRun {
            d,
            opts,
            plan: &plan,
            entries: &entries,
            ready: &ready,
            run_dir: &run_dir,
            step: step.as_ref(),
            no_usb_rule,
        };
        let (ran, slower) = run.attempt(&inv, &flash_dir, rep);
        let problems = close_backup_run(&plan, &run_dir, d, opts.mode);
        if slower && !slow_reads {
            // Nothing was written: the device stays in download mode's
            // loader until it's restarted.
            rep.warn(format!(
                "Reading the device stopped before anything was written ({:#}); trying again 4 KB at a time. Restart the device in download mode.",
                ran.as_ref().unwrap_err()
            ));
            slow_reads = true;
            continue;
        }
        let installed = ran?;
        if !problems.is_empty() {
            return Err(EngineError::new(
                Code::ToolFailed,
                format!(
                    "the device was installed, but its backup is incomplete: {}. The backed-up partitions were not written; keep {} and report this",
                    problems.join("; "),
                    run_dir.display()
                ),
            )
            .into());
        }
        break (run_dir, inv, installed);
    };
    if installed.restarted {
        rep.stage("reboot", "Restarting the device");
        rep.info("The device restarts into Thimsy. The first boot takes a few minutes.");
    }
    let _ = fs::remove_dir_all(&flash_dir);
    let blank_backups = plan
        .backups
        .iter()
        .filter(|b| is_blank(&run_dir.join(format!("{}.img", b.partition))).unwrap_or(false))
        .map(|b| b.partition.clone())
        .collect();
    Ok(FlashResult {
        backup: run_dir.exists().then_some(run_dir),
        blank_backups,
        restarted: Some(installed.restarted),
        verified: installed.verified,
        commands: vec![inv.display()],
    })
}

/// How often [wait_for_restart] looks for the device.
const RESTART_POLL: Duration = Duration::from_millis(500);

/// After a run, whether or not it worked: the images read to be compared
/// (not backups) are removed, and the backups stay where `spd_dump` read
/// them, in the job's backup folder. Returns what's missing or wrong in
/// them.
fn close_backup_run(plan: &SpdPlan, run_dir: &Path, d: &Device, mode: Mode) -> Vec<String> {
    for b in plan.base.iter().chain(&plan.read_back) {
        let _ = fs::remove_file(run_dir.join(base_file(&b.partition)));
    }
    let problems = finish_backups(plan, run_dir);
    if run_dir.join(DEVICE_PARTITIONS).exists() && !run_dir.join(DEVICE_INFO).exists() {
        if let Ok(text) = fs::read_to_string(run_dir.join(DEVICE_PARTITIONS)) {
            let _ = write_device_info(run_dir, d, mode, &text);
        }
    }
    // A run that never got to read anything leaves no empty folder.
    let _ = fs::remove_dir(run_dir);
    problems
}

/// Answers `spd_dump`'s question `n` with `commands` (`writes` of them are
/// writes, which it confirms), then to ask again and then to restart the
/// device.
fn go_on(
    n: usize,
    after: &mut AfterWrites,
    mut commands: Vec<String>,
    writes: usize,
    rep: &Reporter,
) -> Answer {
    commands.extend([SPD_ASK.to_string(), "reset".to_string()]);
    let line = commands.join(" ");
    rep.info(format!("spd_dump goes on with: {line}"));
    after.ask = n + writes + 1;
    Answer::Instead {
        line,
        more: writes + 1,
    }
}

/// One `spd_dump` run of a flash.
struct SpdRun<'a> {
    d: &'a Device,
    opts: &'a FlashOptions,
    plan: &'a SpdPlan,
    entries: &'a [job::EntryHash],
    ready: &'a [ReadyFile],
    run_dir: &'a Path,
    /// The device's download-mode step, shown while waiting.
    step: Option<&'a crate::catalog::Step>,
    /// What the driver step found: Linux has no USB rule for the device.
    no_usb_rule: bool,
}

/// Where a run is once its checks before the first write passed.
#[derive(Debug, Clone, Copy, PartialEq)]
enum Phase {
    /// Writing and erasing, or writing again what didn't read back right.
    Writing,
    /// Everything is written; it's being read back.
    ReadingBack,
    /// Only the restart is left.
    Restarting,
}

/// How far a run has got with what it wrote (see [`SpdRun::written`]).
#[derive(Debug)]
struct AfterWrites {
    phase: Phase,
    /// Which of spd_dump's questions is its next [`SPD_ASK`]; the ones
    /// before it confirm a write or an erase.
    ask: usize,
    /// What's read back, or written again.
    parts: Vec<Write>,
    /// Some of it was written again already.
    again: bool,
    /// Whether everything that was to be read back could be.
    all_read: bool,
}

/// How a run that wrote everything left the device.
#[derive(Debug, PartialEq)]
struct Installed {
    restarted: bool,
    /// None: the recipe reads nothing back.
    verified: Option<bool>,
}

impl SpdRun<'_> {
    /// Everything is written and erased, and `spd_dump` asks what to do now
    /// (its question `n`). First it's told to read the recipe's partitions
    /// back. When it asks again, they're compared: if they're right, or
    /// couldn't be read, it goes on and restarts the device. Those that
    /// differ are written again and read back, once; if one still differs,
    /// this fails, and the device stays as it is, in its loader.
    ///
    /// Nothing here can stop a write halfway: `spd_dump` only asks between
    /// its commands.
    fn written(
        &self,
        n: usize,
        after: &mut AfterWrites,
        watch: &mut SpdWatch,
        flash_dir: &Path,
        rep: &Reporter,
    ) -> Result<Answer> {
        if after.phase == Phase::Writing {
            watch.finish()?;
            if !after.again {
                rep.info("Everything is written");
                rep.stage("verify", "Checking the installation");
            }
            after.phase = Phase::ReadingBack;
            if !self.room_to_read_back(&after.parts, flash_dir) {
                rep.warn("too little free space to read anything back, so it isn't checked");
                after.all_read = false;
                after.phase = Phase::Restarting;
                return Ok(Answer::Planned);
            }
            watch.read_back(&after.parts);
            let commands = read_commands(&after.parts, &run_arg(self.run_dir));
            return Ok(go_on(n, after, commands, 0, rep));
        }
        let names = |parts: &[Write]| {
            let names: Vec<&str> = parts.iter().map(|w| w.partition.as_str()).collect();
            names.join(", ")
        };
        let (mut differ, unread) = compare_read_back(&after.parts, self.run_dir, self.entries);
        if !unread.is_empty() {
            rep.warn(format!(
                "couldn't read {} back from the device, so it isn't checked",
                names(&unread)
            ));
            after.all_read = false;
            if after.again {
                // It was wrong before: nothing says it's right now.
                differ.extend(unread);
            }
        }
        if differ.is_empty() {
            if after.all_read {
                rep.info("What was written reads back right");
            }
            after.phase = Phase::Restarting;
            return Ok(Answer::Planned);
        }
        let names = names(&differ);
        // Written again only from files that are still right themselves.
        let source_is_right = differ.iter().all(|w| {
            let path = flash_dir.join(file_for(&w.partition));
            let sha = util::sha256_file(&path, |_, _| {});
            entry_hash(self.entries, w.index).is_ok_and(|want| sha.is_ok_and(|s| s == want))
        });
        if after.again || !source_is_right {
            let why = if after.again {
                "after writing it twice"
            } else {
                "and its file on this computer changed"
            };
            return Err(EngineError::new(
                Code::InstallNotVerified,
                format!("everything was written, but {names} doesn't read back as it was written, {why}; the device wasn't restarted"),
            )
            .hint("{partition} didn't read back as it was written. Keep the device connected, and don't unplug or restart it yet: it may not start. When you're ready to install again, repeat the download-mode steps, with another cable or USB port if you can, and run the installation again.")
            .fill("{partition}", names)
            .into());
        }
        rep.warn(format!(
            "{names} doesn't read back as it was written; writing it again"
        ));
        let writes = differ.len();
        *watch = SpdWatch::new(&SpdPlan {
            fdl: Vec::new(),
            backups: Vec::new(),
            writes: differ.clone(),
            erases: Vec::new(),
            checks: Vec::new(),
            base: Vec::new(),
            read_back: Vec::new(),
        });
        after.phase = Phase::Writing;
        after.again = true;
        after.parts = differ;
        let commands = write_commands(&after.parts);
        Ok(go_on(n, after, commands, writes, rep))
    }

    /// Whether `parts` fit on the workspace's drive. When it's short, the
    /// unpacked images that are written and never needed again (super, the
    /// biggest, among them) make room; the run removes them at its end
    /// anyway.
    fn room_to_read_back(&self, parts: &[Write], flash_dir: &Path) -> bool {
        let need: u64 = parts.iter().map(|w| w.bytes).sum::<u64>() + (16 << 20);
        // Not known: spd_dump finds out, with everything written.
        let fits = || !crate::disk::probe(self.run_dir).is_ok_and(|p| p.free < need);
        if fits() {
            return true;
        }
        let kept = |w: &Write| self.plan.read_back.iter().any(|r| r.index == w.index);
        for w in self.plan.writes.iter().filter(|w| !kept(w)) {
            let _ = fs::remove_file(flash_dir.join(file_for(&w.partition)));
        }
        fits()
    }

    /// Runs `inv`. Returns its outcome, and whether it stopped while
    /// reading, before anything was confirmed (so nothing was written),
    /// in a way a run reading 4 KB at a time may get past.
    fn attempt(
        &self,
        inv: &Invocation,
        flash_dir: &Path,
        rep: &Reporter,
    ) -> (Result<Installed>, bool) {
        let (d, opts, plan, run_dir) = (self.d, self.opts, self.plan, self.run_dir);
        // The prompt stays up while spd_dump waits for the device; the
        // install stage starts when the device answers (its first
        // BSL_REP_VER line).
        let connected = std::cell::Cell::new(false);
        // What spd_dump said while waiting.
        let wait = std::cell::RefCell::new(WindowsWait::default());
        let watch = std::cell::RefCell::new(SpdWatch::new(plan));
        // Set once the first answer is approved: the device's table, the
        // backups and (update mode) its base were checked. Any write
        // before that is fatal.
        let checked = std::cell::Cell::new(false);
        // Set when the engine stopped spd_dump with its own error, which
        // is reported as it is.
        let ours = std::cell::Cell::new(false);
        // The last planned answer, if there's something to read back, is
        // to the question after the last write and erase.
        let reads_back = !plan.read_back.is_empty();
        let after = std::cell::RefCell::new(AfterWrites {
            phase: Phase::Writing,
            ask: inv.stdin.len() - usize::from(reads_back),
            parts: plan.read_back.clone(),
            again: false,
            all_read: true,
        });
        let on_line = |line: &str| -> Result<()> {
            if !connected.get() {
                if opts.host == Host::Windows {
                    let effects = wait.borrow_mut().line(line);
                    match effects {
                        Ok(effects) => show_wait(rep, self.step, &effects),
                        Err(e) => {
                            ours.set(true);
                            return Err(e);
                        }
                    }
                } else {
                    wait.borrow_mut().seen.line(line);
                }
            }
            if !connected.get()
                && (line.starts_with("BSL_REP_VER") || line.starts_with("load_partition"))
            {
                connected.set(true);
                rep.stage("flash", "Installing Thimsy");
            }
            match watch.borrow_mut().line(line, checked.get())? {
                Some(SpdProgress::Write {
                    partition,
                    done,
                    total,
                    finished: true,
                }) => rep.progress_for("Wrote {partition}", &partition, done, total),
                Some(SpdProgress::Write {
                    partition,
                    done,
                    total,
                    finished: false,
                }) => rep.progress_for("Writing {partition}", &partition, done, total),
                Some(SpdProgress::Read {
                    partition,
                    backup: true,
                    done,
                    total,
                }) => rep.progress_for("Backing up {partition}", &partition, done, total),
                Some(SpdProgress::Read {
                    partition,
                    backup: false,
                    done,
                    total,
                }) => rep.progress_for("Reading {partition}", &partition, done, total),
                Some(SpdProgress::ReadBack {
                    partition,
                    done,
                    total,
                }) => rep.progress_for("Checking {partition}", &partition, done, total),
                None => {}
            }
            Ok(())
        };
        // Nothing is confirmed until no other device is in download mode
        // (one may have joined while this one was waited for; the device
        // keeps its USB ID in the loader), its partition table matches,
        // every backup was read in full, (update mode) the device holds
        // the base the update relies on, and the files to write are still
        // the ones checked.
        let approve = |n: usize| -> Result<Answer> {
            if n == 0 {
                only_one_device(d, rep)?;
                let (text, table) = read_device_table(run_dir)?;
                if let Err(e) = write_device_info(run_dir, d, opts.mode, &text) {
                    rep.warn(format!(
                        "couldn't record which device the backup is from: {e:#}"
                    ));
                }
                check_device(&plan.checks, &table)?;
                rep.info("The device's partition table matches this firmware");
                check_backups(plan, run_dir)?;
                seal_backups(plan, run_dir, rep)?;
                if !plan.base.is_empty() {
                    check_base(plan, run_dir, self.entries)?;
                    rep.info("The device runs the base this update needs");
                }
                check_ready(self.ready, flash_dir)?;
                checked.set(true);
            }
            let mut after = after.borrow_mut();
            if n < after.ask {
                return Ok(Answer::Planned);
            }
            self.written(n, &mut after, &mut watch.borrow_mut(), flash_dir, rep)
        };
        // One run of spd_dump waits for the device, reads the backups, writes,
        // reads back and restarts it.
        let awake = Awake::hold("Installing Thimsy", rep);
        let ran = tools::run_answering(inv, flash_dir, rep, on_line, approve);
        drop(awake);
        let connected = connected.get();
        let (watch, after) = (watch.into_inner(), after.into_inner());
        let ran = ran.and_then(|()| watch.finish());
        let code = ran.as_ref().err().map(|e| crate::error::code_of(e).0);
        // Past the device's partition table (read first), stopped in or
        // just after the reads, before anything was confirmed.
        let slower = code == Some(Code::ToolFailed)
            && !ours.get()
            && connected
            && !checked.get()
            && run_dir.join(DEVICE_PARTITIONS).exists()
            && watch.read_trouble();
        let verified = reads_back.then_some(after.phase == Phase::Restarting && after.all_read);
        let ran = ran.map(|()| Installed {
            restarted: true,
            verified,
        });
        if code == Some(Code::ToolFailed) && !ours.get() && after.phase != Phase::Writing {
            // Everything was written and erased; only reading it back or
            // the restart broke off.
            rep.warn(format!(
                "everything was written, but spd_dump stopped before it restarted the device ({:#})",
                ran.unwrap_err()
            ));
            let done = Installed {
                restarted: false,
                verified,
            };
            return (Ok(done), false);
        }
        let ran = ran.map_err(|e| {
            let code = crate::error::code_of(&e).0;
            if ours.get() {
                return e;
            }
            if code == Code::ToolFailed && !connected {
                // The device never answered: nothing happened on it.
                return not_connected(d, opts.host, &wait.borrow().seen, self.no_usb_rule, e);
            }
            if code != Code::ToolFailed || !checked.get() {
                // Refused or stopped before the first write was confirmed.
                return e;
            }
            e.context("flashing stopped partway: the device may not start until the install is run again, from download mode")
        });
        (ran, slower)
    }
}

/// Automated bootloader unlock (fastboot devices only).
pub fn unlock(cat: &Catalog, device: &str, rep: &Reporter) -> Result<()> {
    let d = cat.device(device)?;
    match d.guides.unlock.route.as_str() {
        "none" => {
            rep.info(format!("{} doesn't need unlocking", d.name));
            Ok(())
        }
        "automated" => {
            // The device's own confirmation step (its last unlock step) when
            // the catalog has one: the keys differ between devices.
            let own = crate::resolve::trs(&d.guides.unlock.steps, &d.name).pop();
            rep.prompt(
                "confirm_unlock",
                own.as_ref()
                    .map_or("Confirm on the device", |s| s.title.as_str()),
                own.as_ref().map_or(
                    "Use the volume keys to choose Unlock, then press Power.",
                    |s| s.body.as_str(),
                ),
                None,
            );
            let inv = Invocation {
                tool: "fastboot".into(),
                args: vec!["flashing".into(), "unlock".into()],
                stdin: vec![],
                answer_prompt: None,
            };
            // The device erases itself when it's unlocked.
            let _awake = Awake::hold("Installing Thimsy", rep);
            tools::run(&inv, Path::new("."), rep, |_| Ok(()))
        }
        _ => Err(EngineError::new(
            Code::UnlockGuided,
            format!("{} is unlocked with upstream's own steps", d.name),
        )
        .hint("Follow the unlock steps shown in the installer, then continue.")
        .into()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn invocation_confirms_every_write() {
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let plan = SpdPlan {
            fdl: vec![
                Fdl {
                    id: "FDL".into(),
                    index: 0,
                    address: 0x65000800,
                },
                Fdl {
                    id: "FDL2".into(),
                    index: 1,
                    address: 0xb4fffe00,
                },
            ],
            backups: vec![Write {
                entry: "ProdNV".into(),
                index: 2,
                partition: "prodnv".into(),
                bytes: 0x4000000,
            }],
            writes: vec![
                Write {
                    entry: "UBOOTLoader".into(),
                    index: 10,
                    partition: "uboot_a".into(),
                    bytes: 1,
                },
                Write {
                    entry: "UBOOTLoader".into(),
                    index: 11,
                    partition: "uboot_b".into(),
                    bytes: 1,
                },
                Write {
                    entry: "Super".into(),
                    index: 47,
                    partition: "super".into(),
                    bytes: 1,
                },
            ],
            erases: vec!["userdata".into()],
            checks: vec![],
            base: vec![],
            read_back: vec![],
        };
        let inv = spd_invocation(d, &plan, "backup", false);
        let s = inv.display();
        assert!(
            s.starts_with(
                "spd_dump --wait 300 keep_charge 1 fdl fdl.img 0x65000800 fdl fdl2.img 0xb4fffe00 partition_list_4k backup/device-partitions.xml read_part"
            ),
            "{s}"
        );
        assert!(s.contains("read_part prodnv 0 0x4000000 backup/prodnv.img"));
        assert!(s.contains("write_part uboot_a uboot_a.img write_part uboot_b uboot_b.img"));
        assert!(s.contains("write_part super super.img erase_part userdata reset"));
        assert_eq!(inv.stdin, vec!["yes"; 4]);
        // Answered one at a time, only when spd_dump asks.
        assert_eq!(inv.answer_prompt.as_deref(), Some("Answer \"yes\""));
    }

    #[test]
    fn device_table_must_match_what_the_firmware_expects() {
        let part = |n: &str, mib: u64| pac::Partition {
            name: n.into(),
            mib,
        };
        let checks = vec![
            ("prodnv".to_string(), 64),
            ("super".to_string(), 5600),
            ("userdata".to_string(), pac::REST_OF_DISK),
        ];
        let good = vec![
            part("prodnv", 64),
            part("splloader", 1),
            part("super", 5600),
            part("userdata", pac::REST_OF_DISK),
        ];
        check_device(&checks, &good).unwrap();
        // RG556-style layout: same USB ID, different table.
        let other = vec![
            part("prodnv", 64),
            part("super", 4096),
            part("cache", 64),
            part("userdata_x", pac::REST_OF_DISK),
        ];
        let err = check_device(&checks, &other).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::WrongDevice);
        let msg = err.to_string();
        assert!(
            msg.contains("super is 4096 MiB on the device, the firmware expects 5600 MiB"),
            "{msg}"
        );
        assert!(msg.contains("userdata is missing"), "{msg}");
        assert!(crate::error::code_of(&err)
            .1
            .unwrap()
            .contains("partition layout"));
        // Only the first differences are listed.
        let many: Vec<(String, u64)> = (0..6).map(|i| (format!("p{i}"), 1)).collect();
        let msg = check_device(&many, &[]).unwrap_err().to_string();
        assert!(msg.contains("and 3 more"), "{msg}");
    }

    #[test]
    fn backup_runs_are_named_by_utc_time() {
        assert_eq!(util::utc_stamp(0), "19700101-000000");
        assert_eq!(util::utc_stamp(951_782_400), "20000229-000000");
        assert_eq!(util::utc_stamp(1_794_503_683), "20261112-171443");
        // Never reused: a second folder in the same second gets a suffix.
        let dir = tempfile::tempdir().unwrap();
        let a = new_backup_run(dir.path(), "").unwrap();
        let b = new_backup_run(dir.path(), "").unwrap();
        assert_ne!(a, b);
        assert!(a.is_dir() && b.is_dir());
    }

    #[test]
    fn a_file_changed_after_its_check_is_read_again() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("super.img");
        let write = |data: &[u8], secs: u64| {
            fs::write(&path, data).unwrap();
            let f = fs::OpenOptions::new().write(true).open(&path).unwrap();
            f.set_modified(std::time::UNIX_EPOCH + Duration::from_secs(secs))
                .unwrap();
        };
        write(b"image", 1_000_000);
        let ready = [ReadyFile {
            name: "super.img".into(),
            sha256: util::sha256_hex(b"image"),
            stamp: FileStamp::of(&path),
        }];
        assert!(ready[0].stamp.is_some());
        check_ready(&ready, dir.path()).unwrap();
        // Only touched: the same bytes.
        write(b"image", 1_000_010);
        check_ready(&ready, dir.path()).unwrap();
        // Other bytes, the same size.
        write(b"imagE", 1_000_020);
        let err = check_ready(&ready, dir.path()).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch);
        assert!(err.to_string().contains("nothing was written"), "{err}");
        fs::remove_file(&path).unwrap();
        assert!(check_ready(&ready, dir.path()).is_err());
    }

    #[test]
    fn backups_are_listed_with_their_checksums_and_a_blank_one_is_told() {
        let dir = tempfile::tempdir().unwrap();
        let sink = std::sync::Arc::new(crate::events::MemorySink::default());
        let rep = Reporter::new(sink.clone());
        let warned = || {
            sink.0
                .lock()
                .unwrap()
                .iter()
                .filter(|e| matches!(e, crate::events::Event::Log { level, .. } if level == "warn"))
                .count()
        };
        let mut plan = plan_writing(&[]);
        plan.backups = vec![planned("prodnv", 4)];
        fs::write(dir.path().join("prodnv.img"), b"abcd").unwrap();
        seal_backups(&plan, dir.path(), &rep).unwrap();
        assert_eq!(
            fs::read_to_string(dir.path().join(BACKUP_SUMS)).unwrap(),
            format!("{}  prodnv.img\n", util::sha256_hex(b"abcd"))
        );
        assert_eq!(warned(), 0);
        // Every byte the same: kept and told, not refused.
        fs::write(dir.path().join("prodnv.img"), [0xFFu8; 4]).unwrap();
        seal_backups(&plan, dir.path(), &rep).unwrap();
        assert_eq!(warned(), 1);
        // One that can't be read back is no backup.
        fs::remove_file(dir.path().join("prodnv.img")).unwrap();
        let err = seal_backups(&plan, dir.path(), &rep).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::ToolFailed);
    }

    #[test]
    fn device_check_ignores_case_and_refuses_an_empty_list() {
        let dev = vec![pac::Partition {
            name: "Super".into(),
            mib: 5600,
        }];
        check_device(&[("super".to_string(), 5600)], &dev).unwrap();
        // Nothing to compare: never "matches".
        let err = check_device(&[], &dev).unwrap_err();
        assert!(err.to_string().contains("nothing to compare"), "{err}");
    }

    fn plan_writing(parts: &[(&str, u64)]) -> SpdPlan {
        SpdPlan {
            fdl: vec![],
            backups: vec![],
            writes: parts
                .iter()
                .enumerate()
                .map(|(i, (p, b))| Write {
                    entry: p.to_uppercase(),
                    index: i,
                    partition: p.to_string(),
                    bytes: *b,
                })
                .collect(),
            erases: vec![],
            checks: vec![],
            base: vec![],
            read_back: vec![],
        }
    }

    fn wrote(partition: &str, done: u64, total: u64, finished: bool) -> SpdProgress {
        SpdProgress::Write {
            partition: partition.to_string(),
            done,
            total,
            finished,
        }
    }

    fn read(partition: &str, backup: bool, done: u64, total: u64) -> SpdProgress {
        SpdProgress::Read {
            partition: partition.to_string(),
            backup,
            done,
            total,
        }
    }

    fn planned(p: &str, bytes: u64) -> Write {
        Write {
            entry: p.to_uppercase(),
            index: 0,
            partition: p.to_string(),
            bytes,
        }
    }

    #[test]
    fn two_devices_in_download_mode_are_refused() {
        use crate::detect::test::{DEVICES, FAIL};
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let sink = std::sync::Arc::new(crate::events::MemorySink::default());
        let rep = Reporter::new(sink.clone());
        let check = |connected: &[(u16, u16)]| {
            let list = connected.iter().map(|(v, p)| (*v, *p, None)).collect();
            DEVICES.with(|d| *d.borrow_mut() = Some(list));
            let r = only_one_device(d, &rep);
            DEVICES.with(|d| *d.borrow_mut() = None);
            r
        };
        let (cube, other) = ((0x1782, 0x4d00), (0x1234, 0x0001));
        // Not connected yet, connected, and beside something else.
        check(&[]).unwrap();
        check(&[cube]).unwrap();
        check(&[other, cube, other]).unwrap();
        assert!(sink.0.lock().unwrap().is_empty());
        for connected in [vec![cube, cube], vec![cube, other, cube, cube]] {
            let err = check(&connected).unwrap_err();
            let (code, hint) = crate::error::code_of(&err);
            assert_eq!(code, Code::MoreThanOneDevice, "{err}");
            let n = connected.iter().filter(|c| **c == cube).count();
            assert!(err.to_string().starts_with(&format!("{n} devices")));
            assert!(err.to_string().ends_with("nothing was written"), "{err}");
            assert!(hint.unwrap().starts_with("Unplug every device except"));
        }
        // USB that can't be listed is said, and stops nothing.
        FAIL.with(|f| f.set(true));
        let went_on = only_one_device(d, &rep);
        FAIL.with(|f| f.set(false));
        went_on.unwrap();
        let said = format!("{:?}", sink.0.lock().unwrap().last().unwrap());
        assert!(
            said.contains("only one device is in download mode"),
            "{said}"
        );
    }

    #[test]
    fn the_device_must_restart_before_a_second_run() {
        use crate::detect::test::{DEVICES, SCANS};
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let cube = (0x1782u16, 0x4d00u16, None::<String>);
        let other = (0x1234u16, 0x0001u16, None::<String>);
        let wait = |scans: Vec<Vec<crate::detect::UsbDevice>>,
                    then: Vec<crate::detect::UsbDevice>| {
            SCANS.with(|s| *s.borrow_mut() = scans.into());
            DEVICES.with(|d| *d.borrow_mut() = Some(then));
            let r = wait_for_restart(d, Duration::from_millis(50), Duration::from_millis(1));
            DEVICES.with(|d| *d.borrow_mut() = None);
            SCANS.with(|s| s.borrow_mut().clear());
            r
        };
        // Still there (in the loader), then gone, then back.
        wait(
            vec![
                vec![cube.clone()],
                vec![cube.clone(), other.clone()],
                vec![other.clone()],
                vec![],
            ],
            vec![cube.clone()],
        )
        .unwrap();
        // Never turned off: says how.
        let err = wait(vec![], vec![cube.clone()]).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::DeviceNotFound);
        assert!(
            err.to_string().contains("stayed in download mode's loader"),
            "{err}"
        );
        assert!(crate::error::code_of(&err)
            .1
            .unwrap()
            .contains("Hold the power button"));
        // Turned off, never back in download mode.
        let err = wait(vec![vec![cube.clone()]], vec![]).unwrap_err();
        assert!(err.to_string().contains("didn't come back"), "{err}");
        // USB can't be listed: no second run against the loader still running.
        crate::detect::test::FAIL.with(|f| f.set(true));
        let err = wait(vec![], vec![cube.clone()]).unwrap_err();
        crate::detect::test::FAIL.with(|f| f.set(false));
        assert_eq!(crate::error::code_of(&err).0, Code::DeviceNotFound);
        assert!(
            err.to_string().contains("couldn't list USB devices"),
            "{err}"
        );
        assert!(crate::error::code_of(&err)
            .1
            .unwrap()
            .contains("restart the device in download mode"));
    }

    #[test]
    fn spd_output_shows_reads_before_the_check() {
        let mut plan = plan_writing(&[("super", 0x10)]);
        plan.backups = vec![planned("prodnv", 0x4000000), planned("miscdata", 0x100000)];
        plan.base = vec![planned("boot_a", 0x4000000)];
        let reads = 0x8100000;
        // One bar: the reads, then the writes.
        let total = reads + 0x10;
        let mut w = SpdWatch::new(&plan);
        // Reads come before the device's table is checked, and aren't writes.
        let got = w
            .line("reading: prodnv, 0x200000 of 0x4000000", false)
            .unwrap();
        assert_eq!(got, Some(read("prodnv", true, 0x200000, total)));
        let got = w
            .line(
                "dump_partition: prodnv+0x0, target: 0x4000000, read: 0x4000000",
                false,
            )
            .unwrap();
        assert_eq!(got, Some(read("prodnv", true, 0x4000000, total)));
        // A finished read isn't counted again, and an unplanned one shows nothing.
        assert!(w
            .line("reading: prodnv, 0x200000 of 0x4000000", false)
            .unwrap()
            .is_none());
        assert!(w
            .line("reading: userdata, 0x10 of 0x20", false)
            .unwrap()
            .is_none());
        w.line(
            "dump_partition: miscdata+0x0, target: 0x100000, read: 0x100000",
            false,
        )
        .unwrap();
        let got = w
            .line("reading: boot_a, 0x9000000 of 0x4000000", false)
            .unwrap();
        assert_eq!(got, Some(read("boot_a", false, reads, total)));
        let got = w
            .line(
                "dump_partition: boot_a+0x0, target: 0x4000000, read: 0x4000000",
                false,
            )
            .unwrap();
        assert_eq!(got, Some(read("boot_a", false, reads, total)));
        // Reads don't stand in for writes, which carry on from them.
        assert!(w.finish().is_err());
        let got = w
            .line("load_partition: super, target: 0x10, written: 0x10", true)
            .unwrap();
        assert_eq!(got, Some(wrote("super", total, total, true)));
        // The 4 KB fallback's lines aren't fatal; an unexpected response is.
        for l in [
            "FDL2 didn't read 0xf000 bytes at a time (0x00fe); reading 4 KB at a time",
            "FDL2 read 0x8000 of 0xf000 bytes; reading 4 KB at a time",
            "reading 0xf000 bytes at a time",
        ] {
            assert!(w.line(l, false).unwrap().is_none(), "{l}");
        }
        assert!(w.line("unexpected response (0x00fe)", false).is_err());
    }

    #[test]
    fn spd_output_reads_one_partition_twice_in_plan_order() {
        // A partition both backed up and read as an update's base: the
        // backup comes first, as in spd_dump's command line.
        let mut plan = plan_writing(&[]);
        plan.backups = vec![planned("prodnv", 0x1000)];
        plan.base = vec![planned("prodnv", 0x1000)];
        let mut w = SpdWatch::new(&plan);
        let line = "dump_partition: prodnv+0x0, target: 0x1000, read: 0x1000";
        assert_eq!(
            w.line("reading: prodnv, 0x800 of 0x1000", false).unwrap(),
            Some(read("prodnv", true, 0x800, 0x2000))
        );
        assert_eq!(
            w.line(line, false).unwrap(),
            Some(read("prodnv", true, 0x1000, 0x2000))
        );
        assert_eq!(
            w.line("reading: prodnv, 0x800 of 0x1000", false).unwrap(),
            Some(read("prodnv", false, 0x1800, 0x2000))
        );
        assert_eq!(
            w.line(line, false).unwrap(),
            Some(read("prodnv", false, 0x2000, 0x2000))
        );
        assert!(w.line(line, false).unwrap().is_none());
    }

    #[test]
    fn spd_output_counts_what_a_short_read_got() {
        let mut plan = plan_writing(&[("super", 0x10)]);
        plan.backups = vec![planned("prodnv", 0x4000000), planned("miscdata", 0x100000)];
        let total = 0x4100010;
        let mut w = SpdWatch::new(&plan);
        // Not fatal here: the backup's size is checked before any write.
        let got = w
            .line(
                "dump_partition: prodnv+0x0, target: 0x4000000, read: 0x2000000",
                false,
            )
            .unwrap();
        assert_eq!(got, Some(read("prodnv", true, 0x2000000, total)));
        let got = w
            .line("reading: miscdata, 0x80000 of 0x100000", false)
            .unwrap();
        assert_eq!(got, Some(read("miscdata", true, 0x2080000, total)));
        // Writes still start after all the planned reads.
        let got = w
            .line("load_partition: super, target: 0x10, written: 0x10", true)
            .unwrap();
        assert_eq!(got, Some(wrote("super", total, total, true)));
    }

    #[test]
    fn spd_output_counts_only_complete_writes() {
        let plan = plan_writing(&[("uboot_a", 0x1000), ("super", 0x15e000000)]);
        let mut w = SpdWatch::new(&plan);
        assert!(w.line("file size : 0x1000", true).unwrap().is_none());
        let got = w
            .line(
                "load_partition: uboot_a, target: 0x1000, written: 0x1000",
                true,
            )
            .unwrap();
        assert_eq!(got, Some(wrote("uboot_a", 0x1000, 0x15e001000, true)));
        // Progress within a long write shows, but doesn't count it written.
        let got = w
            .line("writing: super, 0x8000000 of 0x15e000000", true)
            .unwrap();
        assert_eq!(got, Some(wrote("super", 0x8001000, 0x15e001000, false)));
        assert!(w
            .line("writing: misc, 0x10 of 0x20", true)
            .unwrap()
            .is_none());
        // Not every write was reported: spd_dump's exit status isn't enough.
        let err = w.finish().unwrap_err();
        assert!(err.to_string().contains("super"), "{err}");
        w.line(
            "load_partition: super, target: 0x15e000000, written: 0x15e000000",
            true,
        )
        .unwrap();
        w.finish().unwrap();
    }

    #[test]
    fn spd_output_shows_what_is_read_back() {
        let plan = plan_writing(&[("boot_a", 0x1000), ("super", 0x10), ("dtb_a", 0x800)]);
        let mut w = SpdWatch::new(&plan);
        for (name, bytes) in [("boot_a", 0x1000), ("super", 0x10), ("dtb_a", 0x800)] {
            let line = format!("load_partition: {name}, target: 0x{bytes:x}, written: 0x{bytes:x}");
            w.line(&line, true).unwrap();
        }
        w.read_back(&[planned("boot_a", 0x1000), planned("dtb_a", 0x800)]);
        let got = |w: &mut SpdWatch, line: &str| w.line(line, true).unwrap();
        let read_back = |partition: &str, done| {
            Some(SpdProgress::ReadBack {
                partition: partition.to_string(),
                done,
                total: 0x1800,
            })
        };
        let line = "reading: boot_a, 0x400 of 0x1000";
        assert_eq!(got(&mut w, line), read_back("boot_a", 0x400));
        // One that stops isn't a failed install: the next one follows.
        assert_eq!(got(&mut w, "unexpected response (0x0084)"), None);
        let line = "dump_partition: boot_a+0x0, target: 0x1000, read: 0x400";
        assert_eq!(got(&mut w, line), read_back("boot_a", 0x1000));
        let line = "reading: dtb_a, 0x400 of 0x800";
        assert_eq!(got(&mut w, line), read_back("dtb_a", 0x1400));
        let line = "dump_partition: dtb_a+0x0, target: 0x800, read: 0x800";
        assert_eq!(got(&mut w, line), read_back("dtb_a", 0x1800));
        assert_eq!(got(&mut w, line), None);
        assert_eq!(got(&mut w, "reading: super, 0x1 of 0x10"), None);
        w.finish().unwrap();
    }

    fn names(parts: Vec<Write>) -> Vec<String> {
        parts.into_iter().map(|w| w.partition).collect()
    }

    #[test]
    fn what_was_read_back_is_compared_with_the_images() {
        let dir = tempfile::tempdir().unwrap();
        let mut plan = plan_writing(&[("boot_a", 4), ("dtb_a", 4), ("dtbo_a", 4), ("logo", 4)]);
        let entries: Vec<job::EntryHash> = plan
            .writes
            .iter()
            .map(|w| job::EntryHash {
                index: w.index,
                id: w.entry.clone(),
                size: w.bytes,
                sha256: util::sha256_hex(b"good"),
            })
            .collect();
        // Right, other bytes, cut short, and never read.
        for (name, data) in [("boot_a", "good"), ("dtb_a", "evil"), ("dtbo_a", "goo")] {
            fs::write(dir.path().join(base_file(name)), data).unwrap();
        }
        let (differ, unread) = compare_read_back(&plan.writes, dir.path(), &entries);
        assert_eq!(names(differ), ["dtb_a"]);
        assert_eq!(names(unread), ["dtbo_a", "logo"]);
        assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 0);
        // No checksum to compare with: not checked, not wrong.
        fs::write(dir.path().join(base_file("boot_a")), "good").unwrap();
        plan.writes.truncate(1);
        let (differ, unread) = compare_read_back(&plan.writes, dir.path(), &[]);
        assert_eq!((names(differ).len(), names(unread).len()), (0, 1));
    }

    #[test]
    fn a_partial_write_stops_the_flash() {
        let plan = plan_writing(&[("super", 0x15e000000)]);
        // load_partition breaks off on an unexpected response, says how far
        // it got, and spd_dump may still exit 0.
        let mut w = SpdWatch::new(&plan);
        let err = w
            .line(
                "load_partition: super, target: 0x15e000000, written: 0x3000000",
                true,
            )
            .unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::ToolFailed);
        assert!(
            err.to_string()
                .contains("stopped after 50331648 of 5872025600 bytes"),
            "{err}"
        );
        let err = w.line("unexpected response (0x00fe)", true).unwrap_err();
        assert!(err.to_string().contains("unexpected response"), "{err}");
        // A full write of the wrong size, or of a partition not planned.
        let err = w
            .line("load_partition: super, target: 0x10, written: 0x10", true)
            .unwrap_err();
        assert!(err.to_string().contains("its image is"), "{err}");
        let err = w
            .line("load_partition: prodnv, target: 0x10, written: 0x10", true)
            .unwrap_err();
        assert!(err.to_string().contains("isn't in the plan"), "{err}");
        let err = w.line("load_partition: super, garbled", true).unwrap_err();
        assert!(err.to_string().contains("can't be read"), "{err}");
    }

    #[test]
    fn writing_before_the_device_was_checked_is_fatal() {
        let plan = plan_writing(&[("super", 0x10)]);
        let mut w = SpdWatch::new(&plan);
        // Reading is fine before the check.
        w.line(
            "dump_partition: prodnv+0x0, target: 0x4000000, read: 0x4000000",
            false,
        )
        .unwrap();
        w.line("BSL_REP_VER: \"Spreadtrum Boot Block version 1.1\"", false)
            .unwrap();
        let err = w
            .line("load_partition: super, target: 0x10, written: 0x10", false)
            .unwrap_err();
        assert!(err.to_string().contains("without asking first"), "{err}");
        assert!(w.line("erase_partition: userdata", false).is_err());
        assert!(w.line("writing: super, 0x8000000 of 0x10", false).is_err());
    }

    #[test]
    fn windows_says_why_the_device_couldnt_be_opened() {
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let failed = || anyhow::anyhow!("spd_dump failed: libusb_open_device failed");
        let hint = |e: &anyhow::Error| {
            e.downcast_ref::<EngineError>()
                .and_then(|e| e.hint.clone())
                .unwrap_or_default()
        };
        // What the Windows spd_dump prints while it waits.
        let mut seen = SpdConnect::default();
        seen.line("Waiting for connection (300s)");
        seen.line("Windows has: 1782:4d00 usbser Ports COM5");
        assert_eq!(seen, SpdConnect::default());
        let found = seen.line("download mode uses another driver (usbser Ports COM5), not WinUSB");
        assert_eq!(found.as_deref(), Some("usbser Ports COM5"));
        // A driver spd_dump can't use stops the wait at once...
        match windows_wait_action(&seen, found.as_deref()) {
            WaitAction::Stop(e) => {
                assert_eq!(crate::error::code_of(&e).0, Code::OtherDriver);
                assert!(
                    e.to_string().contains(
                        "Windows gives it another driver (usbser Ports COM5) instead of Unisoc's or WinUSB"
                    ),
                    "{e}"
                );
                // Replaced only with the user's yes, which this asks for.
                let shown = crate::error::shown_hint(&e).unwrap();
                assert!(
                    shown.contains("download mode: usbser Ports COM5. If you agree"),
                    "{shown}"
                );
            }
            other => panic!("{other:?}"),
        }
        // ...and is what's said if spd_dump gives up on it.
        let e = not_connected(d, Host::Windows, &seen, false, failed());
        assert!(
            e.to_string().contains("another driver (usbser Ports COM5)"),
            "{e}"
        );
        assert!(matches!(windows_wait_action(&seen, None), WaitAction::Wait));
        // A lasting problem stops it too, as a problem with the driver.
        let mut fresh = SpdConnect::default();
        let found =
            fresh.line("download mode uses another driver (no driver USB problem 28), not WinUSB");
        match windows_wait_action(&fresh, found.as_deref()) {
            WaitAction::Stop(e) => {
                assert!(
                    e.to_string()
                        .contains("its driver has a problem (no driver USB problem 28)"),
                    "{e}"
                );
                assert!(hint(&e).contains("another USB port"), "{}", hint(&e));
            }
            other => panic!("{other:?}"),
        }
        // No driver (and no problem) yet waits: Windows may be installing
        // one; if spd_dump gives up, that's what's said.
        let mut installing = SpdConnect::default();
        let found =
            installing.line("download mode uses another driver (no driver USB), not WinUSB");
        assert!(matches!(
            windows_wait_action(&installing, found.as_deref()),
            WaitAction::Wait
        ));
        let e = not_connected(d, Host::Windows, &installing, false, failed());
        assert!(
            e.to_string()
                .contains("Windows hasn't given it a driver (no driver USB)"),
            "{e}"
        );
        // Opened in the end: what failed before doesn't matter.
        let mut opened = seen.clone();
        opened.line("connected through Unisoc's driver (COM5, Windows serial I/O)");
        assert_eq!(opened, SpdConnect::default());

        // Unisoc's tools hold the port.
        let mut seen = SpdConnect::default();
        seen.line("serial port COM9 is in use by another program");
        assert_eq!(seen.port_busy.as_deref(), Some("COM9"));
        assert!(matches!(
            windows_wait_action(&seen, None),
            WaitAction::Stop(_)
        ));
        // A new state from spd_dump clears it (said again if it holds).
        let mut later = seen.clone();
        later.line("Windows has: 1782:4d00 sprdvcom Ports COM9");
        assert_eq!(later.port_busy, None);
        assert!(matches!(
            windows_wait_action(&later, None),
            WaitAction::Wait
        ));
        let e = not_connected(d, Host::Windows, &seen, false, failed());
        assert!(
            e.to_string().contains("another program is using it (COM9)"),
            "{e}"
        );
        assert!(hint(&e).contains("ResearchDownload"), "{}", hint(&e));
        // The same when another program holds the device through WinUSB.
        let mut seen = SpdConnect::default();
        seen.line("download mode is connected, but libusb can't open it : LIBUSB_ERROR_ACCESS");
        let e = not_connected(d, Host::Windows, &seen, false, failed());
        assert!(e.to_string().contains("another program is using it"), "{e}");
        assert!(hint(&e).contains("ResearchDownload"), "{}", hint(&e));

        let mut seen = SpdConnect::default();
        seen.line(
            "download mode is connected, but libusb can't open it : LIBUSB_ERROR_NOT_SUPPORTED",
        );
        assert!(seen.other_driver.is_none());
        let e = not_connected(d, Host::Windows, &seen, false, failed());
        assert!(e.to_string().contains("a driver the installer can't use (download mode is connected, but libusb can't open it : LIBUSB_ERROR_NOT_SUPPORTED)"), "{e}");
        assert!(hint(&e).contains("SPRD U2S Diag"), "{}", hint(&e));

        // Never seen at all: repeat the steps.
        let e = not_connected(d, Host::Windows, &SpdConnect::default(), false, failed());
        assert!(e.to_string().contains("never answered"), "{e}");
        assert!(!hint(&e).contains("Device Manager"), "{}", hint(&e));
        // Other hosts never get the Windows driver advice.
        let e = not_connected(d, Host::Macos, &seen, false, failed());
        assert!(e.to_string().contains("never answered"), "{e}");
    }

    #[test]
    fn linux_also_names_a_missing_usb_rule_when_the_device_never_answered() {
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let connected = |ids: Vec<(u16, u16, Option<String>)>| {
            crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = Some(ids));
        };
        let said = |host: Host, no_usb_rule: bool| {
            let failed = anyhow::anyhow!("spd_dump failed: libusb_open_device failed");
            let e = not_connected(d, host, &SpdConnect::default(), no_usb_rule, failed);
            assert_eq!(crate::error::code_of(&e).0, Code::DeviceNotFound);
            (e.to_string(), crate::error::shown_hint(&e).unwrap())
        };
        let access = "Linux doesn't give the installer access";
        let again = "Repeat the download-mode steps and keep holding the button";

        // Gone again, and no rule: both hints, each on its own line. The
        // error says what was found, not that it was the cause.
        connected(vec![]);
        let (message, hint) = said(Host::Linux, true);
        assert!(message.contains("never answered"), "{message}");
        assert!(message.contains("no USB rule"), "{message}");
        let lines: Vec<&str> = hint.lines().collect();
        assert_eq!(lines.len(), 2, "{hint}");
        assert!(lines[0].starts_with(access), "{hint}");
        assert!(lines[1].starts_with(again), "{hint}");
        // Both are the texts every language has already.
        crate::i18n::set_language("de", &cat.files).unwrap();
        let (_, german) = said(Host::Linux, true);
        crate::i18n::set_language("en", &cat.files).unwrap();
        assert_eq!(german.lines().count(), 2, "{german}");
        for (de, en) in german.lines().zip(&lines) {
            assert_ne!(de, *en);
        }

        // With the rule there, only the steps.
        let (message, hint) = said(Host::Linux, false);
        assert!(!message.contains("USB rule"), "{message}");
        assert!(hint.starts_with(again) && !hint.contains('\n'), "{hint}");

        // Still listed: it couldn't be opened, rule or not.
        connected(vec![(0x1782, 0x4d00, None)]);
        for no_usb_rule in [false, true] {
            let (message, hint) = said(Host::Linux, no_usb_rule);
            assert!(message.contains("didn't let the installer open it"));
            assert!(hint.starts_with(access) && !hint.contains('\n'), "{hint}");
        }

        // Other computers have no such rule.
        connected(vec![]);
        for host in [Host::Windows, Host::Macos] {
            assert_eq!(said(host, true), said(host, false));
        }
        crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = None);
    }

    #[test]
    fn windows_wait_follows_spd_dump_through_unisocs_driver() {
        let mut w = WindowsWait::default();
        // Unisoc's driver: spd_dump tries it one way, then the other.
        for line in [
            "Windows has: 1782:4d00 sprdvcom Ports COM5",
            "no answer through Unisoc's driver (COM5, Windows serial I/O)",
            "no answer through Unisoc's driver (COM5, Channel9.dll)",
        ] {
            assert_eq!(w.line(line).unwrap(), vec![]);
        }
        // Neither: the download-mode steps again, and spd_dump keeps
        // waiting for the next connection.
        assert_eq!(
            w.line("the device didn't answer through Unisoc's driver; connect it again")
                .unwrap(),
            vec![
                WaitEffect::Info("The device didn't answer; connect it again"),
                WaitEffect::EnterDownloadMode
            ]
        );
        assert_eq!(w.line("Windows has: no Unisoc USB device").unwrap(), vec![]);
        assert_eq!(
            w.line("connected through Unisoc's driver (COM5, Channel9.dll)")
                .unwrap(),
            vec![]
        );
        assert_eq!(w.seen, SpdConnect::default());
        // A busy port stops it at once.
        let mut w = WindowsWait::default();
        let e = w
            .line("serial port COM5 is in use by another program")
            .unwrap_err();
        assert!(
            e.to_string().contains("another program is using it (COM5)"),
            "{e}"
        );
        // A new state forgets a libusb error from before.
        let mut w = WindowsWait::default();
        w.line("download mode is connected, but libusb can't open it : LIBUSB_ERROR_ACCESS")
            .unwrap();
        assert!(w.seen.unusable.is_some());
        w.line("Windows has: 1782:4d00 WinUSB USBDevice").unwrap();
        assert_eq!(w.seen.unusable, None);
    }

    #[test]
    fn a_driver_problem_is_not_called_another_driver() {
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        for found in [
            "WinUSB USBDevice problem 10",
            "sprdvcom Ports COM5 problem 10",
        ] {
            let mut seen = SpdConnect::default();
            seen.line(&format!(
                "download mode uses another driver ({found}), not WinUSB"
            ));
            let e = not_connected(
                d,
                Host::Windows,
                &seen,
                false,
                anyhow::anyhow!("spd_dump failed"),
            );
            assert!(
                e.to_string()
                    .contains(&format!("its driver has a problem ({found})")),
                "{e}"
            );
            assert!(!e.to_string().contains("instead of"), "{e}");
            let hint = e
                .downcast_ref::<EngineError>()
                .and_then(|e| e.hint.clone())
                .unwrap_or_default();
            assert!(hint.contains("another USB port"), "{hint}");
        }
    }
}
