// On Windows the app starts the engine with pipes; the GUI subsystem keeps a
// console window from flashing up. Run from a terminal, it attaches to it.
#![cfg_attr(windows, windows_subsystem = "windows")]

//! `thimsy-installer`: the engine the Thimsy Installer app runs in the
//! background (see installer/docs/engine-protocol.md). Also usable directly.

use anyhow::{Context, Result};
use clap::{Parser, Subcommand};
use std::path::PathBuf;
use thimsy_engine::{cli, job, pac, pack, Reporter};

#[derive(Parser)]
#[command(
    name = "thimsy-installer",
    version,
    about = "Builds and installs Thimsy OS on supported handhelds"
)]
struct Cli {
    /// JSON Lines output for the app.
    #[arg(long, global = true)]
    json: bool,
    /// Use a catalog directory instead of the built-in one.
    #[arg(long, global = true)]
    catalog: Option<PathBuf>,
    /// Language for messages (Thimsy codes: en ar da de el es fi fr he it ja ko nb nl pl pt ru sv th tr zh-cn zh-tw).
    #[arg(long, global = true, default_value = "en")]
    lang: String,
    /// Pretend to be another host (testing).
    #[arg(long, global = true, hide = true)]
    host: Option<String>,
    #[command(subcommand)]
    cmd: Cmd,
}

#[derive(Subcommand)]
enum Cmd {
    /// List devices and profiles.
    Catalog,
    /// Show what a device + profile install contains.
    Resolve {
        #[arg(long)]
        device: String,
        #[arg(long)]
        profile: String,
        #[arg(long = "set", value_parser = parse_kv)]
        set: Vec<(String, String)>,
    },
    /// Download and build the firmware image.
    Build {
        #[arg(long)]
        device: String,
        #[arg(long)]
        profile: String,
        #[arg(long)]
        workspace: PathBuf,
        #[arg(long = "import")]
        import: Vec<PathBuf>,
        #[arg(long = "set", value_parser = parse_kv)]
        set: Vec<(String, String)>,
        /// Delete each download once it's used.
        #[arg(long)]
        delete_downloads: bool,
    },
    /// Check free space for a build before starting it.
    Space {
        #[arg(long)]
        device: String,
        #[arg(long)]
        profile: String,
        #[arg(long)]
        workspace: PathBuf,
        /// Files or folders the build will use instead of downloading.
        #[arg(long = "import")]
        import: Vec<PathBuf>,
        #[arg(long)]
        delete_downloads: bool,
    },
    /// Remove downloads, images, scratch files or backups from a workspace.
    Clean {
        #[arg(long)]
        workspace: PathBuf,
        #[arg(long)]
        downloads: bool,
        #[arg(long)]
        image: bool,
        #[arg(long)]
        scratch: bool,
        #[arg(long)]
        backup: bool,
        /// Remove only these items (paths `clean --dry-run` listed).
        #[arg(long)]
        path: Vec<PathBuf>,
        #[arg(long)]
        dry_run: bool,
    },
    /// List connected devices and flashing modes.
    Detect {
        #[arg(long)]
        watch: bool,
    },
    /// Install a finished build on the device.
    /// Get a finished build ready to install (no device needed): checks the
    /// image and unpacks the partitions, so installing starts sooner.
    Prepare {
        #[arg(long)]
        job: PathBuf,
        /// full or update: the partitions the install will write.
        #[arg(long, value_parser = ["full", "update"])]
        mode: String,
    },
    Flash {
        #[arg(long)]
        job: PathBuf,
        /// full (fresh install, erases data) or update (keeps data). Required:
        /// the choice is the user's, never a default.
        #[arg(long, value_parser = ["full", "update"])]
        mode: String,
        #[arg(long)]
        dry_run: bool,
    },
    /// Unlock the bootloader (devices with an automated unlock).
    Unlock {
        #[arg(long)]
        device: String,
    },
    /// USB driver (Windows) or USB access (Linux) status / install.
    Drivers {
        #[arg(long)]
        device: String,
        #[arg(long)]
        install: bool,
    },
    /// List the Thimsy Linux devices (a card for a microSD slot).
    LinuxCatalog {
        /// A Thimsy Linux cards file instead of the built-in one.
        #[arg(long)]
        cards: Option<PathBuf>,
    },
    /// List the drives a Thimsy Linux card can be written to.
    Drives {
        #[arg(long)]
        watch: bool,
        /// Also list external drives on other buses.
        #[arg(long)]
        all: bool,
        /// Check each drive against this Thimsy Linux device's card.
        #[arg(long)]
        device: Option<String>,
        #[arg(long)]
        cards: Option<PathBuf>,
    },
    /// Show what a Thimsy Linux device's card holds and downloads.
    CardPlan {
        #[arg(long)]
        device: String,
        /// Turn on an optional firmware pack.
        #[arg(long = "pack")]
        pack: Vec<String>,
        /// Keep a copy of the downloads in this folder.
        #[arg(long)]
        keep_in: Option<PathBuf>,
        #[arg(long)]
        cards: Option<PathBuf>,
    },
    /// Write a Thimsy Linux card (erases the drive).
    CardWrite {
        #[arg(long)]
        device: String,
        /// The drive's path, as `drives` lists it.
        #[arg(long)]
        drive: String,
        /// The drive's fingerprint, as `drives` listed it when the user
        /// confirmed it.
        #[arg(long)]
        fingerprint: String,
        /// Keep the games drive on the card (required choice when it has one).
        #[arg(long, conflicts_with = "erase_library")]
        keep_library: bool,
        /// Erase the games drive on the card too.
        #[arg(long)]
        erase_library: bool,
        #[arg(long = "pack")]
        pack: Vec<String>,
        #[arg(long)]
        keep_in: Option<PathBuf>,
        /// Don't read the card back after writing it.
        #[arg(long)]
        no_verify: bool,
        #[arg(long)]
        dry_run: bool,
        /// The drive's size in whole GB, as the user typed it to confirm a
        /// drive `drives` marks typed (required to write one).
        #[arg(long)]
        confirm_size: Option<u64>,
        #[arg(long)]
        cards: Option<PathBuf>,
    },
    /// Assemble a Thimsy Linux device's card into an image file.
    CardAssemble {
        #[arg(long)]
        device: String,
        #[arg(long)]
        out: PathBuf,
        /// Use the release's pinned GUIDs (the parity check), not random ones.
        #[arg(long)]
        pinned_guids: bool,
        /// Leave the firmware out of the info partition.
        #[arg(long)]
        no_firmware: bool,
        #[arg(long)]
        cards: Option<PathBuf>,
    },
    /// Maintainer tools.
    #[command(subcommand)]
    Dev(Dev),
}

#[derive(Subcommand)]
enum Dev {
    /// List a PAC's entries.
    PacList { pac: PathBuf },
    /// List the logical partitions of a PAC's super entry.
    LpList {
        pac: PathBuf,
        #[arg(long, default_value = "Super")]
        entry: String,
    },
    /// Make a Thimsy package's files and its pack.json from official
    /// firmware and a reference build.
    Pack {
        #[arg(long)]
        source: PathBuf,
        #[arg(long)]
        reference: PathBuf,
        #[arg(long)]
        out: PathBuf,
        /// Catalog device the package is for.
        #[arg(long)]
        device: String,
        #[arg(long)]
        profile: String,
        #[arg(long)]
        system_name: String,
        /// The Thimsy release (default: the catalog's, e.g. "Thimsy 1.0a").
        #[arg(long)]
        release: Option<String>,
        /// Prefix of the patches' names (default: the device id without its
        /// maker and dashes, e.g. rgcube).
        #[arg(long)]
        short: Option<String>,
    },
    /// Write a Thimsy package (tar) from FILES, pack.json first; split into
    /// 1 GB parts if it's over GitHub's 2 GiB asset limit. Prints its name,
    /// size and sha256 (and its parts').
    Bundle {
        #[arg(long)]
        out: PathBuf,
        /// Split above this many bytes (default: just under 2 GiB).
        #[arg(long)]
        max_asset: Option<u64>,
        #[arg(long)]
        part_size: Option<u64>,
        files: Vec<PathBuf>,
    },
    /// List the files in a Thimsy package (or its parts, in order).
    BundleList { files: Vec<PathBuf> },
    /// Download and unpack a device's official source firmware.
    Source {
        #[arg(long)]
        device: String,
        #[arg(long)]
        workspace: PathBuf,
        #[arg(long = "import")]
        import: Vec<PathBuf>,
    },
    /// Validate a catalog directory.
    CheckCatalog,
    /// Write the English source strings (catalog/i18n/en.yaml).
    I18nStrings {
        #[arg(long)]
        src: PathBuf,
        #[arg(long)]
        out: PathBuf,
    },
}

fn parse_kv(s: &str) -> Result<(String, String), String> {
    s.split_once('=')
        .map(|(k, v)| (k.to_string(), v.to_string()))
        .ok_or_else(|| "expected KEY=VALUE".into())
}

fn out(json_mode: bool, v: serde_json::Value) {
    use std::io::Write;
    let text = if json_mode {
        v.to_string()
    } else {
        serde_json::to_string_pretty(&v).unwrap_or_else(|_| v.to_string())
    };
    // The app may be gone (its pipe closed): note it, as for events, rather
    // than panic.
    let mut stdout = std::io::stdout().lock();
    if writeln!(stdout, "{text}")
        .and_then(|_| stdout.flush())
        .is_err()
    {
        thimsy_engine::events::set_parent_gone();
    }
}

#[cfg(windows)]
fn attach_console() {
    // SAFETY: plain Win32 call; failure (no parent console) is fine.
    unsafe {
        windows_sys::Win32::System::Console::AttachConsole(
            windows_sys::Win32::System::Console::ATTACH_PARENT_PROCESS,
        );
    }
}

fn main() {
    #[cfg(windows)]
    attach_console();
    let cli = Cli::parse();
    // Notice the app dying even while nothing is written to it.
    thimsy_engine::tools::watch_parent();
    let rep = if cli.json {
        Reporter::json()
    } else {
        Reporter::text()
    };
    let g = cli::Global {
        json: cli.json,
        catalog: cli.catalog,
        lang: cli.lang,
        host: cli.host,
    };
    let json_mode = g.json;
    let mut print = |v: serde_json::Value| out(json_mode, v);
    let cmd = match cli.cmd {
        Cmd::Dev(dev) => {
            if let Err(e) = dev_command(&g, dev, &rep) {
                rep.error(&e);
                std::process::exit(1);
            }
            return;
        }
        Cmd::Catalog => cli::Command::Catalog,
        Cmd::Resolve {
            device,
            profile,
            set,
        } => cli::Command::Resolve {
            device,
            profile,
            set,
        },
        Cmd::Build {
            device,
            profile,
            workspace,
            import,
            set,
            delete_downloads,
        } => cli::Command::Build {
            device,
            profile,
            workspace,
            import,
            set,
            delete_downloads,
        },
        Cmd::Space {
            device,
            profile,
            workspace,
            import,
            delete_downloads,
        } => cli::Command::Space {
            device,
            profile,
            workspace,
            import,
            delete_downloads,
        },
        Cmd::Clean {
            workspace,
            downloads,
            image,
            scratch,
            backup,
            path,
            dry_run,
        } => cli::Command::Clean {
            workspace,
            downloads,
            image,
            scratch,
            backup,
            paths: path,
            dry_run,
        },
        Cmd::Detect { watch } => cli::Command::Detect { watch },
        Cmd::Prepare { job, mode } => cli::Command::Prepare { job, mode },
        Cmd::Flash { job, mode, dry_run } => cli::Command::Flash { job, mode, dry_run },
        Cmd::Unlock { device } => cli::Command::Unlock { device },
        Cmd::Drivers { device, install } => cli::Command::Drivers { device, install },
        Cmd::LinuxCatalog { cards } => cli::Command::LinuxCatalog { cards },
        Cmd::Drives {
            watch,
            all,
            device,
            cards,
        } => cli::Command::Drives {
            watch,
            all,
            device,
            cards,
        },
        Cmd::CardPlan {
            device,
            pack,
            keep_in,
            cards,
        } => cli::Command::CardPlan {
            device,
            packs: pack,
            keep_in,
            cards,
        },
        Cmd::CardWrite {
            device,
            drive,
            fingerprint,
            keep_library,
            erase_library,
            pack,
            keep_in,
            no_verify,
            dry_run,
            confirm_size,
            cards,
        } => cli::Command::CardWrite {
            device,
            drive,
            fingerprint,
            keep_library,
            erase_library,
            packs: pack,
            keep_in,
            verify: !no_verify,
            dry_run,
            confirm_size,
            cards,
        },
        Cmd::CardAssemble {
            device,
            out,
            pinned_guids,
            no_firmware,
            cards,
        } => cli::Command::CardAssemble {
            device,
            out,
            pinned_guids,
            firmware: !no_firmware,
            cards,
        },
    };
    let code = cli::run(&g, cmd, &rep, &mut print);
    std::process::exit(code);
}

fn dev_command(g: &cli::Global, dev: Dev, rep: &Reporter) -> Result<()> {
    let (cat, _) = cli::setup(g)?;
    match dev {
        Dev::PacList { pac: path } => {
            let p = pac::Pac::open(&path)?;
            println!("version: {}\nalias: {}", p.version(), p.alias());
            for e in &p.entries {
                println!("{:22} {:32} {:>12}", e.id, e.file, e.size);
            }
        }
        Dev::LpList { pac: path, entry } => {
            let p = pac::Pac::open(&path)?;
            let e = p.find(&entry)?;
            let mut f = std::fs::File::open(&path)?;
            for (name, exts) in
                thimsy_engine::lp::Super::new(&mut f, e.offset, e.size).partitions()?
            {
                let size: u64 = exts.iter().map(|x| x.len).sum();
                println!("{name:24} {size:>12}  extents={}", exts.len());
            }
        }
        Dev::Pack {
            source,
            reference,
            out: o,
            device,
            profile,
            system_name,
            release,
            short,
        } => {
            let d = cat.device(&device)?;
            let src = d
                .source
                .as_ref()
                .context("the device has no official firmware in the catalog")?;
            cat.profile(&profile)?;
            let short = short.unwrap_or_else(|| {
                let rest = device.split_once('-').map_or(device.as_str(), |(_, r)| r);
                rest.replace('-', "")
            });
            let target = pack::Target {
                device: device.clone(),
                profile,
                release: release.unwrap_or_else(|| cat.root.release.clone()),
            };
            let r = pack::make(&source, &reference, &o, &short, &system_name, &target, rep)?;
            if r.source_sha256 != src.container.sha256 {
                anyhow::bail!(
                    "{} (sha256 {}) isn't the official firmware the catalog has for {device} ({}, sha256 {}): the installer would refuse this package",
                    source.display(),
                    r.source_sha256,
                    src.contains,
                    src.container.sha256
                );
            }
            println!("{}", serde_json::to_string_pretty(&r)?);
        }
        Dev::Bundle {
            out: o,
            max_asset,
            part_size,
            files,
        } => {
            let refs: Vec<&std::path::Path> = files.iter().map(|p| p.as_path()).collect();
            let e = thimsy_engine::bundle::make(
                &o,
                &refs,
                max_asset.unwrap_or(thimsy_engine::bundle::MAX_ASSET),
                part_size.unwrap_or(thimsy_engine::bundle::PART),
                &mut |d, t| rep.progress("Writing the device pack", d, t),
            )?;
            println!("{}", serde_json::to_string_pretty(&e)?);
        }
        Dev::BundleList { files } => {
            let spans = files
                .iter()
                .map(|p| thimsy_engine::archive::Span::whole(p))
                .collect::<Result<Vec<_>>>()?;
            let b = thimsy_engine::bundle::Bundle::index(&spans)?;
            for (name, m) in &b.members {
                println!("{:>12}  {name}", m.size);
            }
        }
        Dev::I18nStrings { src, out: path } => {
            let strings = thimsy_engine::i18n::source_strings(&cat, &src)?;
            let mut body = String::from(
                "# Source strings (English): thimsy-installer dev i18n-strings. Don't edit.\n",
            );
            for s in &strings {
                let q = serde_json::to_string(s)?;
                body.push_str(&format!("{q}: {q}\n"));
            }
            std::fs::write(&path, body)?;
            println!("{} strings -> {}", strings.len(), path.display());
        }
        Dev::Source {
            device,
            workspace,
            import,
        } => {
            let p = job::prepare_source(&cat, &device, &workspace, &import, rep)?;
            println!("{}", p.display());
        }
        Dev::CheckCatalog => {
            println!(
                "catalog {} ok: {} devices, {} profiles",
                cat.root.version,
                cat.devices.len(),
                cat.profiles.len()
            );
        }
    }
    Ok(())
}
