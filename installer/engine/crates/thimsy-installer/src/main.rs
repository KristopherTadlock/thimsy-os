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
        /// Which Thimsy package to use when the server has a newer one than
        /// an earlier build downloaded. Without it, the build stops then.
        #[arg(long, value_parser = ["cached", "newest"])]
        package: Option<String>,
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
        /// Remove only these items (paths `clean --dry-run` listed). Not
        /// together with the kinds above.
        #[arg(long)]
        path: Vec<PathBuf>,
        /// Remove nothing: list what the same command would remove, or
        /// everything `clean` can remove when nothing is chosen.
        #[arg(long)]
        dry_run: bool,
    },
    /// List connected devices and flashing modes.
    Detect {
        #[arg(long)]
        watch: bool,
    },
    /// Get a finished build ready to install (no device needed): checks the
    /// image and unpacks the partitions, so installing starts sooner.
    Prepare {
        #[arg(long)]
        job: PathBuf,
        /// full or update: the partitions the install will write.
        #[arg(long, value_parser = ["full", "update"])]
        mode: String,
    },
    /// Install a finished build on the device.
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
        /// Windows: replace another maker's driver for the device's download
        /// mode with Unisoc's, once the device connects.
        #[arg(long, conflicts_with = "install")]
        replace: bool,
    },
    /// List a U-Boot FIT, or put a unit's own BL31 into it (decision 18):
    /// --bl31 is an ELF, a FIT read from the unit, or an extract directory.
    Bl31 {
        /// The FIT (u-boot.itb or a uboot partition image).
        fit: PathBuf,
        #[arg(long)]
        bl31: Option<PathBuf>,
        #[arg(long)]
        out: Option<PathBuf>,
    },
    /// Write thimsy/install.json (the chosen Linux profile, for the
    /// first-boot wizard) on a mounted data partition.
    Preseed {
        #[arg(long)]
        device: String,
        /// Linux profile: small, medium, large or ultra.
        #[arg(long)]
        profile: String,
        /// The mounted data partition root.
        #[arg(long)]
        root: PathBuf,
        /// Replace an existing different install.json.
        #[arg(long)]
        force: bool,
    },
    /// Prepare storage on a mounted card: layout, pack-ins, your ROMs and
    /// BIOS. Never formats, never deletes, never overwrites your files.
    Storage {
        /// The mounted card or drive root.
        #[arg(long)]
        root: PathBuf,
        /// A pack-in tree (ROMs/ and ES-DE/, as thimsy-packins ships).
        #[arg(long)]
        packins: Option<PathBuf>,
        /// Your ROM folder to sort onto the card.
        #[arg(long)]
        roms: Option<PathBuf>,
        /// Your BIOS folder to copy into bios/.
        #[arg(long)]
        bios: Option<PathBuf>,
        #[arg(long)]
        dry_run: bool,
        /// The root identity a preview reported (`root_id`); a real
        /// run repeating it refuses a different card at the same path.
        /// Empty means the preview reported none.
        #[arg(long)]
        confirm_root_id: Option<String>,
    },
    /// Write a Thimsy Linux boot card: the image, then the games drive
    /// created at full card size. Erases the whole card.
    SdcardWrite {
        #[arg(long)]
        device: String,
        /// The Linux disk image file.
        #[arg(long)]
        image: PathBuf,
        /// The card or USB drive (whole disk, e.g. /dev/sdb).
        #[arg(long)]
        drive: PathBuf,
        /// The drive size you confirmed, in bytes. The write refuses a
        /// drive of any other size.
        #[arg(long)]
        confirm_size: u64,
        /// The image's expected sha256 (64 hex digits). The write refuses
        /// an image that doesn't hash to it, before erasing the card.
        #[arg(long)]
        expect_sha256: Option<String>,
        #[arg(long)]
        dry_run: bool,
        /// The drive serial a dry run reported (`drive_serial`); a
        /// write repeating it refuses a same-size card swapped in
        /// since the check. Empty means the check reported none.
        #[arg(long)]
        confirm_serial: Option<String>,
        /// The disk sequence number a dry run reported (`drive_seq`); a
        /// write repeating it refuses a card put into the same reader
        /// since the check. Empty means the check reported none.
        #[arg(long)]
        confirm_seq: Option<String>,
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
        #[arg(long, value_parser = clap::value_parser!(u64).range(1..))]
        part_size: Option<u64>,
        #[arg(required = true)]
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
    /// Validate the catalog given with --catalog (default: the built-in one).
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
    // Notice the app dying even while nothing is written to it. Without
    // --json a person started the run, and it may outlive their terminal.
    if cli.json {
        thimsy_engine::tools::watch_parent();
    }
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
            package,
        } => cli::Command::Build {
            device,
            profile,
            workspace,
            import,
            set,
            delete_downloads,
            package: match package.as_deref() {
                Some("cached") => job::PackageChoice::Cached,
                Some("newest") => job::PackageChoice::Newest,
                _ => job::PackageChoice::Ask,
            },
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
        Cmd::Drivers {
            device,
            install,
            replace,
        } => cli::Command::Drivers {
            device,
            install,
            replace,
        },
        Cmd::Bl31 { fit, bl31, out } => cli::Command::Bl31 { fit, bl31, out },
        Cmd::Preseed {
            device,
            profile,
            root,
            force,
        } => cli::Command::Preseed {
            device,
            profile,
            root,
            force,
        },
        Cmd::Storage {
            root,
            packins,
            roms,
            bios,
            dry_run,
            confirm_root_id,
        } => cli::Command::Storage {
            root,
            packins,
            roms,
            bios,
            dry_run,
            confirm_root_id,
        },
        Cmd::SdcardWrite {
            device,
            image,
            drive,
            confirm_size,
            expect_sha256,
            dry_run,
            confirm_serial,
            confirm_seq,
        } => cli::Command::SdcardWrite {
            device,
            image,
            drive,
            confirm_size,
            expect_sha256,
            dry_run,
            confirm_serial,
            confirm_seq,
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
            // Before anything is written: a refused package must not be left
            // looking like a good one.
            rep.info("Checking the official firmware");
            let source_sha = thimsy_engine::util::sha256_file(&source, |_, _| {})?;
            if source_sha != src.container.sha256 {
                anyhow::bail!(
                    "{} (sha256 {source_sha}) isn't the official firmware the catalog has for {device} ({}, sha256 {}): the installer would refuse this package",
                    source.display(),
                    src.contains,
                    src.container.sha256
                );
            }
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
