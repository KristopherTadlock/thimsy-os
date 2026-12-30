//! The commands the app runs (docs/engine-protocol.md), exactly as the
//! `thimsy-installer` binary runs them: output lines go to `out`, events to
//! the reporter. Kept in the library so tests (and the protocol samples in
//! docs/protocol-samples) see the same lines the app does.

use crate::catalog::{Catalog, InstallSupport};
use crate::error::EngineError;
use crate::host::Host;
use crate::i18n::tr;
use crate::Code;
use crate::{
    bl31, detect, drivers, flash, job, preseed, resolve, runlog, sdcard, storage, Reporter,
};
use anyhow::{Context, Result};
use serde_json::{json, Value};
use std::path::PathBuf;

/// Options every command takes.
#[derive(Debug, Clone, Default)]
pub struct Global {
    /// JSON Lines output for the app.
    pub json: bool,
    /// A catalog directory instead of the built-in one.
    pub catalog: Option<PathBuf>,
    /// Language code for messages.
    pub lang: String,
    /// Pretend to be another host (testing).
    pub host: Option<String>,
}

#[derive(Debug, Clone)]
pub enum Command {
    Catalog,
    Resolve {
        device: String,
        profile: String,
        set: Vec<(String, String)>,
    },
    Build {
        device: String,
        profile: String,
        workspace: PathBuf,
        import: Vec<PathBuf>,
        set: Vec<(String, String)>,
        delete_downloads: bool,
        package: job::PackageChoice,
    },
    Space {
        device: String,
        profile: String,
        workspace: PathBuf,
        import: Vec<PathBuf>,
        delete_downloads: bool,
    },
    Clean {
        workspace: PathBuf,
        downloads: bool,
        image: bool,
        scratch: bool,
        backup: bool,
        paths: Vec<PathBuf>,
        dry_run: bool,
    },
    Detect {
        watch: bool,
    },
    Prepare {
        job: PathBuf,
        mode: String,
    },
    Flash {
        job: PathBuf,
        mode: String,
        dry_run: bool,
    },
    Unlock {
        device: String,
    },
    Drivers {
        device: String,
        install: bool,
        replace: bool,
    },
    /// Put a unit's own BL31 into a FIT (decision 18), or list a FIT.
    Bl31 {
        fit: PathBuf,
        bl31: Option<PathBuf>,
        out: Option<PathBuf>,
    },
    /// Write the first-start preseed (thimsy/install.json) on a mounted
    /// data partition.
    Preseed {
        device: String,
        profile: String,
        root: PathBuf,
        force: bool,
    },
    /// Prepare storage on a mounted card (universal_installer.md 7.3).
    Storage {
        root: PathBuf,
        packins: Option<PathBuf>,
        roms: Option<PathBuf>,
        bios: Option<PathBuf>,
        dry_run: bool,
        /// The root identity the preview reported (`root_id`); the
        /// real run repeats it. See `storage::StorageOptions`.
        confirm_root_id: Option<String>,
    },
    /// Write a Thimsy Linux boot card (universal_installer.md 7.3).
    SdcardWrite {
        device: String,
        image: PathBuf,
        drive: PathBuf,
        /// The drive size the user confirmed, bytes.
        confirm_size: u64,
        /// The image sha256 the caller expects, when it knows one (e.g.
        /// from the download it approved). Checked before the card is
        /// touched, as is the catalog's `linux.image_sha256` when set;
        /// the two must agree.
        expect_sha256: Option<String>,
        dry_run: bool,
        /// The serial the dry-run check reported (`drive_serial`);
        /// the write repeats it. See `sdcard::check_confirm_serial`.
        confirm_serial: Option<String>,
        /// The disk's sequence number the check reported (`drive_seq`);
        /// the write repeats it too. See `sdcard::check_confirm_seq`.
        confirm_seq: Option<String>,
    },
}

impl Command {
    /// Commands whose last line is always a `result` (`ok:false` after an
    /// error).
    pub fn streaming(&self) -> bool {
        matches!(
            self,
            Command::Build { .. }
                | Command::Prepare { .. }
                | Command::Flash { .. }
                | Command::Unlock { .. }
                | Command::Drivers { .. }
                | Command::Clean { .. }
                | Command::SdcardWrite { .. }
                | Command::Storage { .. }
                | Command::Preseed { .. }
                | Command::Bl31 { .. }
        )
    }
}

/// Whether `out` would be written inside the folder `dir`: its folder (the
/// current one for a bare file name, whose `parent()` is the empty path)
/// is `dir` or below it.
pub(crate) fn out_inside(out: &std::path::Path, dir: &std::path::Path) -> bool {
    let parent = out
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(std::path::Path::new("."));
    match (std::fs::canonicalize(parent), std::fs::canonicalize(dir)) {
        (Ok(p), Ok(d)) => p.starts_with(&d),
        _ => false,
    }
}

/// Loads the catalog, activates the language and picks the host.
pub fn setup(g: &Global) -> Result<(Catalog, Host)> {
    let cat = match &g.catalog {
        Some(d) => Catalog::from_dir(d)?,
        None => Catalog::bundled()?,
    };
    let lang = if g.lang.is_empty() { "en" } else { &g.lang };
    crate::i18n::set_language(lang, &cat.files)?;
    let host = match &g.host {
        Some(h) => Host::parse(h).context("unknown host")?,
        None => Host::current(),
    };
    Ok((cat, host))
}

/// Runs one command. On failure the error event is emitted (and, for
/// streaming commands in JSON mode, a final `result` with `ok:false`);
/// returns the process exit code. Commands that build or change something
/// also write everything to a log file (see [`crate::runlog`]).
pub fn run(g: &Global, cmd: Command, rep: &Reporter, out: &mut dyn FnMut(Value)) -> i32 {
    let streaming = cmd.streaming();
    let drivers_for = match &cmd {
        Command::Drivers { device, .. } => Some(device.clone()),
        _ => None,
    };
    let ready = setup(g);
    let catalog_version = ready.as_ref().ok().map(|(c, _)| c.root.version.clone());
    let log = runlog::start(g, &cmd, catalog_version.as_deref(), rep);
    let logged;
    let rep = match &log {
        Some(l) => {
            logged = runlog::reporter(rep, l);
            &logged
        }
        None => rep,
    };
    let mut out = |v: Value| {
        if let Some(l) = &log {
            l.output(&v);
        }
        out(v);
    };
    // A panic still ends the log: what, where, and a footer; then it goes
    // on as before.
    let done = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        dispatch(cmd, ready, rep, &mut out)
    }));
    let done = match done {
        Ok(done) => done,
        Err(payload) => {
            if let Some(l) = &log {
                l.panicked(&runlog::panic_text(payload.as_ref()));
            }
            std::panic::resume_unwind(payload);
        }
    };
    let code = match done {
        Ok(()) => 0,
        Err(e) => {
            rep.error(&e);
            if g.json && streaming {
                let mut result = json!({"type": "result", "ok": false});
                // A failed driver install still says where things stand.
                if let Some(device) = drivers_for {
                    if let Ok((cat, host)) = setup(g) {
                        if let Ok(d) = cat.device(&device) {
                            let st = drivers::status(d, host);
                            result["status"] = json!(st.status);
                            result["detail"] = json!(st.detail);
                        }
                    }
                }
                out(result);
            }
            1
        }
    };
    if let Some(l) = &log {
        l.finish(code);
    }
    code
}

fn dispatch(
    cmd: Command,
    ready: Result<(Catalog, Host)>,
    rep: &Reporter,
    out: &mut dyn FnMut(Value),
) -> Result<()> {
    let (cat, host) = ready?;
    match cmd {
        Command::Catalog => {
            let devices: Vec<_> = cat
                .devices
                .iter()
                .map(|d| {
                    let here = resolve::install_here(d, host);
                    let host_message =
                        (here == InstallSupport::None).then(|| resolve::host_text(d, host));
                    let mut support = d.support.clone();
                    if let Some(install) = support.install.get_mut(&host) {
                        *install = here;
                    }
                    json!({
                        "id": d.id, "name": d.name, "maker": d.maker, "soc": d.soc, "display": d.display,
                        "status": d.status, "support": support, "blocks": d.blocks.iter().map(|n| tr(n)).collect::<Vec<_>>(),
                        "host_message": host_message,
                        "notes": d.notes.iter().map(|n| tr(n)).collect::<Vec<_>>(),
                        "buildable": d.buildable(), "linux": d.linux.is_some(),
                        "linux_profiles": d.linux.as_ref().map(|l| l.profiles.clone()).unwrap_or_default(),
                        "linux_bl31_swap": d.linux.as_ref().is_some_and(|l| l.bl31_swap),
                        "linux_min_card_bytes": d.linux.as_ref().map_or(0, |l| l.min_card_bytes),
                    })
                })
                .collect();
            let profiles: Vec<_> = cat
                .profiles
                .iter()
                .map(|p| json!({"id": p.id, "name": tr(&p.name), "summary": tr(&p.summary), "available": cat.profile_published(&p.id)}))
                .collect();
            out(
                json!({"type": "catalog", "version": cat.root.version, "release": cat.root.release,
                "engine": crate::VERSION, "host": host, "devices": devices, "profiles": profiles}),
            );
        }
        Command::Resolve {
            device,
            profile,
            set,
        } => {
            let plan = resolve::resolve(&cat, &device, &profile, &set, host)?;
            out(serde_json::to_value(plan)?);
        }
        Command::Build {
            device,
            profile,
            workspace,
            import,
            set,
            delete_downloads,
            package,
        } => {
            let opts = job::BuildOptions {
                device,
                profile,
                workspace,
                imports: import,
                overrides: set,
                host,
                delete_downloads,
                package,
            };
            let rec = job::build(&cat, &opts, rep)?;
            let dir = job::job_dir(&opts.workspace, &rec.device, &rec.profile);
            out(
                json!({"type": "result", "ok": true, "job": dir, "image": rec.image, "bytes": rec.bytes,
                "sha256": rec.sha256, "matches_reference": rec.matches_reference}),
            );
        }
        Command::Space {
            device,
            profile,
            workspace,
            import,
            delete_downloads,
        } => {
            let sc = job::check_space(
                &cat,
                &device,
                &profile,
                &workspace,
                &import,
                delete_downloads,
            )?;
            out(serde_json::to_value(sc)?);
        }
        Command::Clean {
            workspace,
            downloads,
            image,
            scratch,
            backup,
            paths,
            dry_run,
        } => {
            let mut kinds = Vec::new();
            for (on, k) in [
                (downloads, "downloads"),
                (image, "image"),
                (scratch, "scratch"),
                (backup, "backup"),
            ] {
                if on {
                    kinds.push(k);
                }
            }
            // `--backup --path RUN` reads as "this backup", and would remove
            // them all: what can't be made again isn't left to a guess.
            if !kinds.is_empty() && !paths.is_empty() {
                return Err(EngineError::new(
                    Code::BadInput,
                    "--path removes only the items it names and can't be used together with \
                     --downloads, --image, --scratch or --backup; nothing was removed",
                )
                .into());
            }
            // What was there before cleaning.
            let mut items = job::cleanable(&cat, &workspace);
            let freed = if dry_run {
                // With a choice, just what the real run would remove.
                if !kinds.is_empty() || !paths.is_empty() {
                    items = job::choose(items, &kinds, &paths)?;
                }
                0
            } else {
                job::clean(&cat, &workspace, &kinds, &paths)?
            };
            out(json!({"type": "result", "ok": true, "items": items, "freed": freed}));
        }
        Command::Detect { watch } => {
            let mut last = None;
            loop {
                let seen = detect::scan(&cat)?;
                if last.as_ref() != Some(&seen) {
                    out(json!({"type": "devices", "devices": seen}));
                    last = Some(seen);
                } else {
                    crate::events::check_app();
                }
                // An app that died can't stop the watch.
                if !watch || crate::events::parent_gone() {
                    break;
                }
                std::thread::sleep(std::time::Duration::from_millis(800));
            }
        }
        Command::Prepare { job, mode } => {
            let r = flash::prepare(&cat, &job, flash::Mode::parse(&mode)?, rep)?;
            out(json!({"type": "result", "ok": true, "files": r.files, "bytes": r.bytes}));
        }
        Command::Flash { job, mode, dry_run } => {
            let opts = flash::FlashOptions {
                job,
                mode: flash::Mode::parse(&mode)?,
                dry_run,
                host,
            };
            let r = flash::flash(&cat, &opts, rep)?;
            out(json!({
                "type": "result",
                "ok": true,
                "backup": r.backup,
                "blank_backups": r.blank_backups,
                "commands": r.commands,
                "restarted": r.restarted,
                "verified": r.verified,
            }));
        }
        Command::Unlock { device } => {
            flash::unlock(&cat, &device, rep)?;
            out(json!({"type": "result", "ok": true}));
        }
        Command::Bl31 {
            fit,
            bl31: src,
            out: out_path,
        } => {
            let blob = bl31::read_fit(&fit)?;
            match (src, out_path) {
                (Some(src), Some(out_path)) => {
                    let same = |a: &std::path::Path, b: &std::path::Path| {
                        std::fs::canonicalize(a)
                            .ok()
                            .is_some_and(|x| std::fs::canonicalize(b).ok().as_ref() == Some(&x))
                    };
                    let inside_src = src.is_dir() && out_inside(&out_path, &src);
                    if same(&out_path, &fit) || same(&out_path, &src) || inside_src {
                        return Err(EngineError::new(
                            Code::BadInput,
                            "--out must not overwrite the FIT or the BL31 source",
                        )
                        .into());
                    }
                    let segs = bl31::read_source(&src)?;
                    let new = bl31::swap(&blob, &segs, Some(bl31::UBOOT_PARTITION_BYTES))?;
                    crate::util::write_atomic(&out_path, &new)?;
                    let sha = crate::util::sha256_file(&out_path, |_, _| {})?;
                    if sha != crate::util::sha256_hex(&new) {
                        return Err(EngineError::new(
                            Code::VerifyFailed,
                            "the written FIT did not read back as written",
                        )
                        .into());
                    }
                    out(json!({"type": "result", "ok": true, "out": out_path,
                        "segments": segs.len(), "bytes": new.len(), "sha256": sha}));
                }
                (None, None) => {
                    let bad = bl31::check_hashes(&blob)?;
                    out(json!({"type": "result", "ok": bad.is_empty(),
                        "images": bl31::describe(&blob)?, "hash_problems": bad}));
                }
                _ => {
                    return Err(
                        EngineError::new(Code::BadInput, "--bl31 and --out go together").into(),
                    )
                }
            }
        }
        Command::Preseed {
            device,
            profile,
            root,
            force,
        } => {
            let d = cat.device(&device)?;
            let path = preseed::write_preseed(&root, d, &profile, force)?;
            out(json!({"type": "result", "ok": true, "path": path,
                "profile": profile}));
        }
        Command::Storage {
            root,
            packins,
            roms,
            bios,
            dry_run,
            confirm_root_id,
        } => {
            let opts = storage::StorageOptions {
                root,
                packins,
                roms,
                bios,
                dry_run,
                confirm_root_id,
            };
            let r = storage::prepare(&cat, &opts, rep)?;
            out(json!({"type": "result", "ok": true, "dry_run": dry_run,
                "root_id": r.root_id,
                "folders_made": r.folders_made, "copied": r.copied,
                "kept_identical": r.kept_identical, "kept_changed": r.kept_changed,
                "failed": r.failed, "unplaced": r.unplaced}));
        }
        Command::SdcardWrite {
            device,
            image,
            drive,
            confirm_size,
            expect_sha256,
            dry_run,
            confirm_serial,
            confirm_seq,
        } => {
            let d = cat.device(&device)?;
            let linux = d.linux.as_ref().ok_or_else(|| {
                crate::EngineError::new(
                    crate::Code::BadInput,
                    format!("{device} has no Thimsy Linux card image"),
                )
            })?;
            // The catalog's published hash and the caller's must agree;
            // whichever is known is checked before the card is touched.
            let expected_sha256 = match (&expect_sha256, &linux.image_sha256) {
                (Some(caller), Some(catalog))
                    if crate::util::normalize_sha256(caller).as_deref()
                        != Some(catalog.as_str()) =>
                {
                    return Err(crate::EngineError::new(
                        crate::Code::BadInput,
                        "the expected image sha256 does not match the catalog's",
                    )
                    .into());
                }
                (Some(caller), _) => Some(caller.clone()),
                (None, catalog) => catalog.clone(),
            };
            let target = sdcard::check_target(&drive, confirm_size)?;
            // The check's approval binds to this drive, not just its
            // path and size: a same-size card swapped in since the
            // dry run is refused here, before anything is erased.
            sdcard::check_confirm_serial(&target, confirm_serial.as_deref())?;
            sdcard::check_confirm_seq(&target, confirm_seq.as_deref())?;
            if target.size < linux.min_card_bytes {
                return Err(crate::EngineError::new(
                    crate::Code::DriveTooSmall,
                    format!(
                        "the card is {} bytes; {device} needs at least {}",
                        target.size, linux.min_card_bytes
                    ),
                )
                .into());
            }
            let mut img = std::fs::File::open(&image)
                .with_context(|| format!("opening the Linux image {}", image.display()))?;
            // The image must not be the drive: writing it onto itself
            // would destroy the source as it is read. The canonical
            // paths catch the same path on every host; dev+inode
            // below also catches a hard link or a second node for the
            // same disk on Unix.
            if std::fs::canonicalize(&image)
                .ok()
                .is_some_and(|p| std::fs::canonicalize(&drive).ok().as_ref() == Some(&p))
            {
                return Err(crate::EngineError::new(
                    crate::Code::BadInput,
                    "the image and the drive are the same file",
                )
                .into());
            }
            #[cfg(unix)]
            {
                use std::os::unix::fs::MetadataExt;
                let (im, dm) = (img.metadata()?, std::fs::metadata(&drive)?);
                if im.dev() == dm.dev() && im.ino() == dm.ino() {
                    return Err(crate::EngineError::new(
                        crate::Code::BadInput,
                        "the image and the drive are the same file",
                    )
                    .into());
                }
            }
            if dry_run {
                let gpt = sdcard::read_image_gpt(&mut img)?;
                let guard = sdcard::has_guard(&mut img, &gpt)?;
                let (first, last) =
                    sdcard::preflight(&gpt, img.metadata()?.len(), target.size, guard)?;
                // The dry run approves this exact image, hash included:
                // it always hashes the image it checked and reports
                // the hash, pinned or not, so the write repeats it as
                // --expect-sha256 and an image file swapped since the
                // check is refused. (No device pins a hash yet, so
                // reporting only a pinned hash reported null and bound
                // nothing.)
                let image_sha256 = match &expected_sha256 {
                    Some(expected) => sdcard::check_image_sha256(&mut img, expected, rep)?,
                    None => sdcard::hash_image(&mut img, rep)?,
                };
                // What a real write would keep and still owe, so the app
                // can say both before anything is erased: an old library
                // re-adopted (an exFAT at its own extent, a FAT or ext2/3/4
                // up to the last usable sector), the programs that do not
                // come onto such a card, and the BL31 swap.
                let mut disk = sdcard::open_drive(&drive, &target, false)?;
                let adopted = sdcard::kept_library(&mut disk, first, last)?;
                let (games_last, games_adopted) = match adopted {
                    Some(sectors) if sectors > 0 => (first + sectors - 1, true),
                    _ => (last, false),
                };
                out(json!({"type": "result", "ok": true, "dry_run": true,
                    "image_sha256": image_sha256,
                    "drive_serial": target.serial,
                    "drive_seq": target.seq,
                    "games_bytes": (games_last - first + 1) * sdcard::SECTOR,
                    "games_adopted": games_adopted,
                    "programs": sdcard::programs_missing(guard, games_adopted),
                    "bl31_swap_required": linux.bl31_swap}));
            } else {
                let mut disk = sdcard::open_drive(&drive, &target, true)?;
                // Checked again now that it is open, and once more after
                // the image is hashed, right before the first erase.
                let unchanged = || -> Result<()> {
                    let again = sdcard::check_target(&drive, confirm_size)?;
                    if again.size != target.size
                        || again.serial != target.serial
                        || again.seq != target.seq
                    {
                        return Err(crate::EngineError::new(
                            crate::Code::DriveChanged,
                            "the drive changed before writing started",
                        )
                        .into());
                    }
                    Ok(())
                };
                unchanged()?;
                if linux.bl31_swap {
                    rep.warn(
                        "this device needs its own BL31 swapped in (decision 18); \
                         that step is not part of sdcard-write yet",
                    );
                }
                let r = sdcard::write_linux_card(
                    &mut img,
                    &mut disk,
                    target.size,
                    expected_sha256.as_deref(),
                    &unchanged,
                    rep,
                )?;
                out(
                    json!({"type": "result", "ok": true, "image_bytes": r.image_bytes,
                    "image_sha256": r.image_sha256, "games_bytes": r.games_bytes,
                    "games_adopted": r.games_adopted, "programs": r.programs,
                    "drive_serial": target.serial,
                    "bl31_swap_required": linux.bl31_swap}),
                );
            }
        }
        Command::Drivers {
            device,
            install,
            replace,
        } => {
            let d = cat.device(&device)?;
            if replace {
                drivers::replace_for(d, host, rep)?;
            } else if install {
                drivers::install_for(d, host, rep)?;
            }
            let st = drivers::status(d, host);
            out(json!({"type": "result", "ok": true, "status": st.status, "detail": st.detail}));
        }
    }
    Ok(())
}
