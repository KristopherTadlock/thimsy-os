//! The commands the app runs (docs/engine-protocol.md), exactly as the
//! `thimsy-installer` binary runs them: output lines go to `out`, events to
//! the reporter. Kept in the library so tests (and the protocol samples in
//! docs/protocol-samples) see the same lines the app does.

use crate::catalog::{Catalog, InstallSupport};
use crate::host::Host;
use crate::i18n::tr;
use crate::{detect, drivers, flash, job, resolve, runlog, unlock, Reporter};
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
        /// Install workspace (the SPD unlock holds its lock, like flash).
        workspace: Option<PathBuf>,
        /// The user confirmed unlocking erases this device.
        consent_erase: bool,
        /// Who the consent is for: USB serial when known, else the
        /// device name as shown to the user.
        identity: Option<String>,
        /// locked | unlocked | unknown, as the user/app established it.
        lock_state: String,
        /// Folder holding the SPD unlock tool, user-chosen. Without
        /// it, the bundled catalog-pinned component is run.
        component_dir: Option<PathBuf>,
        /// Run a user-chosen component folder that doesn't match the
        /// catalog pins (development/recovery; logged).
        allow_unpinned_component: bool,
        /// The user confirmed removing an incompatible WinUSB driver
        /// package for download mode and installing Unisoc's driver.
        consent_driver_fix: bool,
        dry_run: bool,
        /// Handshake-only probe (spd-t820): capture + VER check,
        /// nothing beyond the sync byte sent.
        probe: bool,
    },
    Drivers {
        device: String,
        install: bool,
        /// With install: also disable a scoped WinUSB package (backed up, re-enabled afterwards) for
        /// download mode (the user's click is the consent).
        fix_winusb: bool,
        /// Report the driver fix plan without changing anything.
        dry_run: bool,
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
        )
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
                    json!({
                        "id": d.id, "name": d.name, "maker": d.maker, "soc": d.soc, "display": d.display,
                        "status": d.status, "support": d.support, "blocks": d.blocks.iter().map(|n| tr(n)).collect::<Vec<_>>(),
                        "host_message": (d.install_on(host) == InstallSupport::None).then(|| resolve::host_text(d, host)),
                        "notes": d.notes.iter().map(|n| tr(n)).collect::<Vec<_>>(),
                        "buildable": d.buildable(),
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
        } => {
            let opts = job::BuildOptions {
                device,
                profile,
                workspace,
                imports: import,
                overrides: set,
                host,
                delete_downloads,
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
            // What was there before cleaning.
            let items = job::cleanable(&cat, &workspace);
            let freed = if dry_run {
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
                }
                if !watch {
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
            out(json!({"type": "result", "ok": true, "backup": r.backup, "commands": r.commands}));
        }
        Command::Unlock {
            device,
            workspace,
            consent_erase,
            identity,
            lock_state,
            component_dir,
            allow_unpinned_component,
            consent_driver_fix,
            dry_run,
            probe,
        } => {
            let opts = unlock::UnlockOptions {
                device,
                host,
                workspace,
                consent_erase,
                identity,
                lock_state: unlock::LockState::parse(&lock_state)?,
                component_dir,
                allow_unpinned_component,
                consent_driver_fix,
                dry_run,
                probe,
            };
            let r = unlock::unlock(&cat, &opts, rep)?;
            out(json!({"type": "result", "ok": true, "outcome": r.outcome,
                "verified": r.verified, "method": r.method, "commands": r.commands}));
        }
        Command::Drivers {
            device,
            install,
            fix_winusb,
            dry_run,
        } => {
            let d = cat.device(&device)?;
            if dry_run {
                let plan = drivers::driver_fix_plan(d);
                if plan.needed() || !plan.shared.is_empty() {
                    rep.info("Driver fix that would run (with confirmation and administrator permission):");
                    for line in plan.describe(d) {
                        rep.info(format!("  {line}"));
                    }
                } else {
                    rep.info(
                        "No driver fix needed: Unisoc's USB driver is the driver for download mode",
                    );
                }
            } else if install && fix_winusb {
                drivers::fix_for(d, host, true, rep)?;
            } else if install {
                drivers::install_for(d, host, rep)?;
            }
            let st = drivers::status(d, host);
            out(json!({"type": "result", "ok": true, "status": st.status, "detail": st.detail}));
        }
    }
    Ok(())
}
