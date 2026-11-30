//! The commands the app runs (docs/engine-protocol.md), exactly as the
//! `thimsy-installer` binary runs them: output lines go to `out`, events to
//! the reporter. Kept in the library so tests (and the protocol samples in
//! docs/protocol-samples) see the same lines the app does.

use crate::catalog::{Catalog, InstallSupport};
use crate::host::Host;
use crate::i18n::tr;
use crate::{
    cardplan, cardwrite, detect, drivers, drives, flash, job, linuxcat, resolve, runlog, Reporter,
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
    },
    /// The Thimsy Linux devices (linux-cfw-flow 5.2).
    LinuxCatalog {
        /// A cards file instead of the bundled one.
        cards: Option<PathBuf>,
    },
    /// The drives a card can be written to.
    Drives {
        watch: bool,
        all: bool,
        /// Refuse drives too small for this device's card, and find its
        /// games drive.
        device: Option<String>,
        cards: Option<PathBuf>,
    },
    /// What a device's card holds and downloads.
    CardPlan {
        device: String,
        packs: Vec<String>,
        keep_in: Option<PathBuf>,
        cards: Option<PathBuf>,
    },
    /// Write a Thimsy Linux card.
    CardWrite {
        device: String,
        drive: String,
        fingerprint: String,
        keep_library: bool,
        erase_library: bool,
        packs: Vec<String>,
        keep_in: Option<PathBuf>,
        verify: bool,
        dry_run: bool,
        /// The drive's size in whole GB, as the user typed it.
        confirm_size: Option<u64>,
        cards: Option<PathBuf>,
    },
    /// Assemble a device's card into a file (the release build).
    CardAssemble {
        device: String,
        out: PathBuf,
        pinned_guids: bool,
        firmware: bool,
        cards: Option<PathBuf>,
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
                | Command::CardWrite { .. }
                | Command::CardAssemble { .. }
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
                // A card write that failed after wiping the card says how it
                // left it, so the app can find the card again.
                if let Some(after) = crate::error::drive_after_of(&e) {
                    result["drive_after"] = after;
                }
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
        Command::Unlock { device } => {
            flash::unlock(&cat, &device, rep)?;
            out(json!({"type": "result", "ok": true}));
        }
        Command::Drivers { device, install } => {
            let d = cat.device(&device)?;
            if install {
                drivers::install_for(d, host, rep)?;
            }
            let st = drivers::status(d, host);
            out(json!({"type": "result", "ok": true, "status": st.status, "detail": st.detail}));
        }
        Command::LinuxCatalog { cards } => {
            let loaded = linuxcat::load(&cat.files, cards.as_deref())?;
            // The variant pictures, fetched on demand and cached.
            let pictures = match &loaded {
                Some(l) => cardplan::fetch_pictures(
                    &l.cards,
                    &cardplan::pictures_dir(),
                    &cardplan::quiet(),
                ),
                None => Default::default(),
            };
            out(cardplan::catalog_line(loaded.as_ref(), &pictures));
        }
        Command::Drives {
            watch,
            all,
            device,
            cards,
        } => {
            let needs = match &device {
                Some(id) => {
                    let l = linux_cards(&cat, cards.as_deref(), false)?;
                    let d = l.cards.device(id)?;
                    let layout = l.cards.layout_of(d);
                    d.card.as_ref().zip(layout).map(|(c, layout)| drives::Needs {
                        min_bytes: c.min_bytes,
                        games_start: layout.games_start,
                    })
                }
                None => None,
            };
            let mut last = None;
            loop {
                let seen = drives::list(&drives::System, all, needs)?;
                if last.as_ref() != Some(&seen) {
                    out(json!({"type": "drives", "drives": seen}));
                    last = Some(seen);
                }
                if !watch {
                    break;
                }
                std::thread::sleep(std::time::Duration::from_millis(1000));
            }
        }
        Command::CardPlan {
            device,
            packs,
            keep_in,
            cards,
        } => {
            let l = linux_cards(&cat, cards.as_deref(), false)?;
            out(cardplan::plan_line(&l.cards, &device, &packs, keep_in.as_deref())?);
        }
        Command::CardWrite {
            device,
            drive,
            fingerprint,
            keep_library,
            erase_library,
            packs,
            keep_in,
            verify,
            dry_run,
            confirm_size,
            cards,
        } => {
            let l = linux_cards(&cat, cards.as_deref(), false)?;
            if l.source == "bundled" {
                rep.info(linuxcat::NO_FETCH);
            }
            let library = match (keep_library, erase_library) {
                (true, true) => {
                    return Err(crate::EngineError::new(
                        crate::Code::BadInput,
                        "choose --keep-library or --erase-library, not both",
                    )
                    .into())
                }
                (true, false) => cardwrite::LibraryChoice::Keep,
                (false, true) => cardwrite::LibraryChoice::Erase,
                (false, false) => cardwrite::LibraryChoice::Unset,
            };
            let opts = cardwrite::WriteOptions {
                device,
                drive,
                fingerprint,
                library,
                packs,
                keep_in,
                verify,
                dry_run,
                confirm_size,
            };
            out(cardwrite::write(&l.cards, &opts, &drives::System, rep)?);
        }
        Command::CardAssemble {
            device,
            out: file,
            pinned_guids,
            firmware,
            cards,
        } => {
            // card-assemble alone takes file:// addresses (it never touches
            // a drive): the release build assembles parts not yet published.
            let l = linux_cards(&cat, cards.as_deref(), true)?;
            let opts = cardwrite::AssembleOptions {
                device,
                out: file,
                pinned_guids,
                firmware,
            };
            out(cardwrite::assemble(&l.cards, &opts, rep)?);
        }
    }
    Ok(())
}

/// The Thimsy Linux cards file: `file`, or the bundled one; `local` lets
/// `file` use `file://` addresses.
fn linux_cards(
    cat: &Catalog,
    file: Option<&std::path::Path>,
    local: bool,
) -> Result<linuxcat::Loaded> {
    linuxcat::load_with(&cat.files, file, local)?.ok_or_else(|| {
        crate::EngineError::new(
            crate::Code::BadPackage,
            "this installer has no Thimsy Linux cards file",
        )
        .hint("This Thimsy Installer can't make Thimsy Linux cards. Download the latest installer, then try again.")
        .into()
    })
}
