//! Bootloader unlock: the vendor-standard fastboot route, and the Unisoc
//! T820 route (`spd-t820`) that prompts the user through the unlock.
//! See docs/unlock-integration.md for the integration design and
//! docs/native-unlock-tool.md for the tool.
//!
//! The T820 unlock tool is Thimsy's own native C tool
//! (`installer/tools/unlock-t820-native/`, built in CI per host:
//! Windows serial over sprdvcom, Linux/macOS libusb bulk), shipped in
//! `engine/tools/unlock-t820/` beside the payload files (committed,
//! pinned per file by sha256 in the catalog once extracted). It runs
//! the one T820 sequence for all six T820 devices:
//!
//! - started with the catalog's args (`--device <id> --wait N
//!   exec_addr ... fdl ... exec`) *before* the device is plugged in,
//!   so it catches the first BootROM appearance (pre-arm +
//!   fresh-plug), in the component folder so the payloads are beside
//!   it;
//! - has **no confirmation prompt**: once it connects it runs the whole
//!   sequence. So every check that can refuse — consent bound to the
//!   device, exactly one download-mode device, driver conflict,
//!   companion files — happens before launch, and a WinUSB connection
//!   line on Windows can only be reported and stopped after the fact,
//!   never promised as caught before anything happened;
//! - prints no lock-flag signal the engine can rely on, so a clean exit
//!   is `unlocked_unverified`: the user confirms the on-screen flag
//!   (after the reboot and wipe prompt) before installing. Exit code
//!   alone is never taken as success.

use crate::catalog::{Catalog, Device, UnlockComponent, T820_UNLOCK_DEVICE_IDS};
use crate::detect;
use crate::drivers;
use crate::error::{Code, EngineError};
use crate::events::Reporter;
use crate::flash::{WaitEffect, WindowsWait};
use crate::host::Host;
use crate::job;
use crate::tools::{self, Invocation};
use crate::util;
use anyhow::Result;
use std::cell::{Cell, RefCell};
use std::path::{Path, PathBuf};

/// What the user (or the app, from its journey question and the device's
/// own screen) says about the lock state. There is no reliable machine
/// signal before the unlock on this family, so `Unknown` refuses rather
/// than guessing: re-running an unlock erases the device again.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LockState {
    Locked,
    Unlocked,
    Unknown,
}

impl LockState {
    pub fn parse(s: &str) -> Result<LockState> {
        match s {
            "locked" => Ok(LockState::Locked),
            "unlocked" => Ok(LockState::Unlocked),
            "unknown" => Ok(LockState::Unknown),
            _ => Err(EngineError::new(
                Code::BadInput,
                format!("lock state must be locked, unlocked or unknown, not {s:?}"),
            )
            .into()),
        }
    }
}

#[derive(Debug, Clone)]
pub struct UnlockOptions {
    pub device: String,
    pub host: Host,
    /// The install workspace; the spd-t820 unlock holds its lock, like
    /// flashing, so an unlock and a flash can't run at once.
    pub workspace: Option<PathBuf>,
    /// The explicit erase consent, set only after the user confirmed the
    /// wipe (and the permanent boot warning) for this device.
    pub consent_erase: bool,
    /// Who the consent is for: the device's USB serial when known, else
    /// its name as shown to the user. Required for spd-t820.
    pub identity: Option<String>,
    pub lock_state: LockState,
    /// Folder holding the unlock tool, chosen by the user (command
    /// line only; the app never passes one). Without it, the bundled
    /// catalog-pinned component is run. A chosen folder must match the
    /// catalog pins unless `allow_unpinned_component` is set.
    pub component_dir: Option<PathBuf>,
    /// Run a user-chosen component folder even when it doesn't match
    /// the catalog pins (development/recovery escape hatch; logged).
    /// Never set by the app, and never applies to the bundled copy.
    pub allow_unpinned_component: bool,
    /// The user confirmed removing an incompatible WinUSB driver
    /// package for download mode and installing Unisoc's driver
    /// (administrator permission asked at that step). Without it a
    /// driver conflict refuses; nothing is removed silently.
    pub consent_driver_fix: bool,
    pub dry_run: bool,
    /// Handshake-only probe (spd-t820 only): capture, sync, VER
    /// identity check, log, exit — nothing beyond the sync byte is
    /// sent, so no erase consent or lock state is needed, but the
    /// identity must still name the selected device. Capture
    /// rehearsal before a real unlock (docs/unlock-test-plan.md).
    pub probe: bool,
}

#[derive(Debug, Clone)]
pub struct UnlockResult {
    /// not_needed | already_unlocked | unlocked | unlocked_unverified | dry_run | probe_ok
    pub outcome: String,
    /// The lock-flag signal was seen (or the device needed no unlock).
    /// False means the tool finished but the user must confirm the
    /// on-screen flag before installing.
    pub verified: bool,
    pub method: Option<String>,
    /// Tool command lines run (or, for a dry run, that would run).
    pub commands: Vec<String>,
}

/// The native tool's fresh capture ignores a device that was already
/// in download mode when capture armed (a stale BootROM window may
/// never answer) and waits for an unplug/replug. Its log line is the
/// signal to show the download-mode steps again, since the pre-arm
/// prompt has already been shown by then.
fn present_at_arm(line: &str) -> bool {
    line.trim().starts_with("stage: capture-present-at-arm")
}

fn guided(why: String) -> anyhow::Error {
    EngineError::new(Code::UnlockGuided, why)
        .hint("Follow the unlock steps shown in the installer, then continue.")
        .into()
}

/// Runs the device's unlock route. Guided devices (and automated devices
/// on a host where their unlock doesn't run) fail with `unlock_guided`.
pub fn unlock(cat: &Catalog, opts: &UnlockOptions, rep: &Reporter) -> Result<UnlockResult> {
    let d = cat.device(&opts.device)?;
    let u = &d.guides.unlock;
    if opts.probe && !(u.route == "automated" && u.method.as_deref() == Some("spd-t820")) {
        return Err(EngineError::new(
            Code::BadInput,
            format!(
                "the {} has no spd-t820 unlock to probe; nothing was run",
                d.name
            ),
        )
        .into());
    }
    match u.route.as_str() {
        "none" => {
            rep.info(format!("{} doesn't need unlocking", d.name));
            Ok(UnlockResult {
                outcome: "not_needed".into(),
                verified: true,
                method: None,
                commands: vec![],
            })
        }
        "automated" if u.method.as_deref() == Some("fastboot") => {
            if !u.automated_on(opts.host) {
                return Err(guided(
                    format!(
                        "{}'s automated unlock doesn't run on {}; it is unlocked with upstream's own steps there",
                        d.name,
                        opts.host.display()
                    ),
                ));
            }
            fastboot_unlock(d, rep)
        }
        "automated" if u.method.as_deref() == Some("spd-t820") => spd_unlock(cat, d, opts, rep),
        "automated" => Err(EngineError::new(
            Code::BadInput,
            format!(
                "{} has an automated unlock with no known method ({:?}); nothing was run",
                d.name, u.method
            ),
        )
        .into()),
        _ => Err(guided(format!(
            "{} is unlocked with upstream's own steps",
            d.name
        ))),
    }
}

/// Vendor-standard `fastboot flashing unlock`, confirmed on the device.
fn fastboot_unlock(d: &Device, rep: &Reporter) -> Result<UnlockResult> {
    // The device's own confirmation step (its last unlock step) when the
    // catalog has one: the keys differ between devices.
    let own = crate::resolve::trs(&d.guides.unlock.steps, &d.name).pop();
    rep.stage("unlock", "Unlocking");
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
    let display = inv.display();
    tools::run(&inv, Path::new("."), rep, |_| Ok(()))?;
    Ok(UnlockResult {
        outcome: "unlocked".into(),
        // Confirmed on the device itself; fastboot only succeeds then.
        verified: true,
        method: Some("fastboot".into()),
        commands: vec![display],
    })
}

/// The component executable and the invocation to run, resolved and
/// hash-checked. `user_supplied` is whether it came from a folder the
/// user chose (the only way an unpinned component ever runs).
struct Component {
    exe: PathBuf,
    dir: PathBuf,
    invocation: Invocation,
    sha256: String,
    /// (name, sha256) of each required companion file, for the run log.
    companions: Vec<(String, String)>,
    user_supplied: bool,
}

fn component_invocation(d: &Device, c: &UnlockComponent, dir: &Path, exe_name: &str) -> Invocation {
    let fill = |a: &String| {
        a.replace(
            "{wait_seconds}",
            &d.guides.unlock.wait_seconds().to_string(),
        )
        .replace("{component_dir}", &dir.display().to_string())
        .replace("{device}", &d.id)
    };
    // Catalog validation requires args: the exact sequence the
    // published package runs. No stdin answers and no confirmation
    // prompt — the real tool asks nothing; if a different build ever
    // did ask, its stdin is already closed and it gives up.
    Invocation {
        tool: exe_name.to_string(),
        args: c.args.iter().map(fill).collect(),
        stdin: vec![],
        answer_prompt: None,
    }
}

/// The probe invocation: same tool, selection gates and wait, but
/// `--probe` and no sequence — the tool itself refuses a probe that
/// carries exec_addr/fdl/exec, so this can never become a run.
fn probe_invocation(d: &Device, exe_name: &str) -> Invocation {
    Invocation {
        tool: exe_name.to_string(),
        args: vec![
            "--probe".into(),
            "--device".into(),
            d.id.clone(),
            "--confirm-device".into(),
            d.id.clone(),
            "--wait".into(),
            d.guides.unlock.wait_seconds().to_string(),
        ],
        stdin: vec![],
        answer_prompt: None,
    }
}

fn resolve_component(d: &Device, opts: &UnlockOptions) -> Result<Component> {
    let c = d
        .guides
        .unlock
        .component
        .as_ref()
        .expect("catalog validation requires a component for spd-t820");
    let exe_name = format!("{}{}", c.file, opts.host.exe_suffix());
    let (dir, user_supplied) = match &opts.component_dir {
        Some(dir) => (dir.clone(), true),
        None if c.pinned() => match tools::locate_dir(tools::UNLOCK_T820_DIR) {
            Ok(dir) => (dir, false),
            Err(_) => {
                return Err(EngineError::new(
                    Code::UnlockComponentMissing,
                    format!(
                        "the {} unlock tool bundled with this installer ({}/{exe_name}) is missing; nothing was erased",
                        d.name,
                        tools::UNLOCK_T820_DIR
                    ),
                )
                .hint("Reinstall Thimsy Installer: one of its tools is missing.")
                .into());
            }
        },
        None => {
            // Unpinned means user-supplied only. Refuse before looking
            // in the tools folder: the installer's own flashing
            // spd_dump lives there under the same name and must never
            // be mistaken for the unlock package's copy.
            return Err(EngineError::new(
                Code::UnlockComponentMissing,
                format!(
                    "the {} unlock tool ({exe_name}) isn't bundled with this installer yet, and no folder holding it was chosen; nothing was erased",
                    d.name
                ),
            )
            .hint("Follow the guided unlock steps shown in the installer.")
            .into());
        }
    };
    // Absolute, so running it with its folder as cwd can't resolve a
    // relative --component-dir against itself.
    let dir = std::path::absolute(&dir).unwrap_or(dir);
    let exe = dir.join(&exe_name);
    // Every file the component needs, in check order: the executable,
    // the companions its command line loads, and any other pinned file
    // (the exec_addr payload). All are checked — present, and matching
    // their pin — before any device step, naming the file, rather than
    // failing halfway through the sequence.
    // A probe sends nothing beyond the sync byte and loads no
    // payload, so it needs only the tool itself — on Linux/macOS the
    // packaged artifact ships the tool without the payloads (the
    // full unlock isn't claimed there yet), and requiring them
    // would block the very rehearsal that validates the host.
    let mut names: Vec<String> = vec![exe_name.clone()];
    for name in if opts.probe { &[][..] } else { &c.requires[..] } {
        if !names.iter().any(|n| n.eq_ignore_ascii_case(name)) {
            names.push(name.clone());
        }
    }
    for f in if opts.probe { &[][..] } else { &c.files[..] } {
        if !names.iter().any(|n| n.eq_ignore_ascii_case(&f.name)) {
            names.push(f.name.clone());
        }
    }
    let mut hashes: Vec<(String, String)> = Vec::new();
    for name in &names {
        let path = dir.join(name);
        if !path.is_file() {
            return Err(if user_supplied {
                EngineError::new(
                    Code::UnlockComponentMissing,
                    format!(
                        "{name} isn't in {}; the unlock tool needs it beside {exe_name}, and nothing was erased",
                        dir.display()
                    ),
                )
                .hint("Choose the whole UnlockBootloader folder from the unlock package obtained from its public upstream, or follow the guided unlock steps shown in the installer.")
            } else {
                EngineError::new(
                    Code::UnlockComponentMissing,
                    format!(
                        "{name} is missing from the unlock tool bundled with this installer ({}); nothing was erased",
                        dir.display()
                    ),
                )
                .hint("Reinstall Thimsy Installer: one of its tools is missing.")
            }
            .into());
        }
        let sha256 = util::sha256_file(&path, |_, _| {})?;
        if let Some(pin) = c.pin_for(name) {
            // The bundled copy always matches its pins; a user-chosen
            // folder must too, unless the user explicitly allowed an
            // unpinned component (logged by the caller).
            if pin != sha256 && !(user_supplied && opts.allow_unpinned_component) {
                let what = format!(
                    "{name} doesn't match the version this installer expects (sha256 {sha256}, expected {pin}); nothing was erased"
                );
                return Err(if user_supplied {
                    EngineError::new(Code::HashMismatch, what)
                        .hint("Use the unlock tool version the installer expects, obtained from its public upstream.")
                } else {
                    EngineError::new(Code::HashMismatch, what)
                        .hint("Reinstall Thimsy Installer: one of its tools doesn't match the version it expects.")
                }
                .into());
            }
        }
        hashes.push((name.clone(), sha256));
    }
    let sha256 = hashes[0].1.clone();
    let companions = hashes[1..].to_vec();
    Ok(Component {
        invocation: component_invocation(d, c, &dir, &exe_name),
        exe,
        dir,
        sha256,
        companions,
        user_supplied,
    })
}

/// Refuses when the connected download-mode devices contradict the
/// consent: more than one (the tool would open the first it finds, and
/// the USB ID is shared across the family), or one whose serial is not
/// the consented identity. None connected is fine before the plug-in
/// prompt, and while the tool holds the port Windows may not list it.
fn check_connected(cat: &Catalog, d: &Device, identity: &str) -> Result<()> {
    let seen = detect::seen_download(cat, d).map_err(|e| {
        EngineError::new(
            Code::DeviceNotFound,
            format!("USB devices can't be listed ({e:#}), so the unlock can't check which device is connected; nothing was erased"),
        )
        .hint("Close programs that might be using USB devices, then try again.")
    })?;
    check_seen(d, identity, &seen)
}

fn check_seen(d: &Device, identity: &str, seen: &[detect::Seen]) -> Result<()> {
    if seen.len() > 1 {
        return Err(EngineError::new(
            Code::WrongDevice,
            format!(
                "{} devices are in Unisoc download mode; unlocking acts on the first one found, and they can't be told apart by USB ID; nothing was erased",
                seen.len()
            ),
        )
        .hint("Disconnect every other device in download mode, then try again.")
        .into());
    }
    // The consent must name this device: its name/id as shown to the
    // user, or the serial of the one connected download-mode device.
    // Any other identity (a stale confirmation for another unit, a
    // mistyped CLI value) refuses even before plug-in, because once
    // the tool is waiting it acts on whatever appears.
    let serial = seen.first().and_then(|s| s.serial.as_deref());
    if identity != d.name && identity != d.id && Some(identity) != serial {
        return Err(EngineError::new(
            Code::WrongDevice,
            // No serials in the message: run logs are shared.
            "the unlock was confirmed for a different device than the one selected; nothing was erased".to_string(),
        )
        .hint("Confirm the unlock for the selected device, then try again.")
        .into());
    }
    Ok(())
}

fn spd_unlock(
    cat: &Catalog,
    d: &Device,
    opts: &UnlockOptions,
    rep: &Reporter,
) -> Result<UnlockResult> {
    let u = &d.guides.unlock;
    rep.stage("unlock_check", "Checking the unlock");
    // Mistaken-selection guard, independent of the catalog: the T820
    // tool runs only for the six T820 devices, whatever the catalog
    // says. Catalog validation already refuses spd-t820 elsewhere;
    // this is the second lock on the same door.
    if !T820_UNLOCK_DEVICE_IDS.contains(&d.id.as_str()) {
        return Err(EngineError::new(
            Code::WrongDevice,
            format!(
                "the {} isn't one of the six Unisoc T820 devices the automated unlock supports ({}); nothing was run",
                d.name,
                T820_UNLOCK_DEVICE_IDS.join(", ")
            ),
        )
        .hint("Select the device you actually have, then start again. Unlocking a different Unisoc device with the T820 tool could damage it.")
        .into());
    }
    // Host gate: the full unlock runs only where the catalog claims
    // it (`hosts`, Windows today). A probe is the per-host validation
    // step that earns a host its claim, so it bypasses host
    // membership — and only that: route/method (checked by the
    // caller), the six-device allowlist above, identity, exactly-one
    // and the per-host driver check below all still apply. Android
    // has no native tool build, so no probe there either.
    let probe_host = matches!(opts.host, Host::Windows | Host::Linux | Host::Macos);
    if !u.automated_on(opts.host) && !(opts.probe && probe_host) {
        return Err(guided(format!(
            "{}'s automated unlock runs on {} only; on {} it is unlocked with upstream's own steps",
            d.name,
            u.hosts
                .iter()
                .map(|h| h.display())
                .collect::<Vec<_>>()
                .join(", "),
            opts.host.display()
        )));
    }
    if !opts.probe && opts.lock_state == LockState::Unlocked {
        rep.info(format!(
            "{} is already unlocked; unlocking again would erase it, so nothing was run",
            d.name
        ));
        return Ok(UnlockResult {
            outcome: "already_unlocked".into(),
            verified: true,
            method: Some("spd-t820".into()),
            commands: vec![],
        });
    }
    if !opts.probe && opts.lock_state == LockState::Unknown {
        return Err(EngineError::new(
            Code::UnlockLockUnknown,
            format!(
                "whether the {} is already unlocked isn't known, and unlocking an unlocked device erases it again; nothing was run",
                d.name
            ),
        )
        .hint("If it already runs custom firmware, choose the already-unlocked journey instead. Only unlock a device still on its original firmware.")
        .into());
    }
    let identity = opts
        .identity
        .as_deref()
        .map(str::trim)
        .filter(|s| !s.is_empty());
    if !opts.dry_run {
        if opts.probe && identity.is_none() {
            return Err(EngineError::new(
                Code::UnlockConsentMissing,
                "the probe doesn't name the device it is for; nothing was run".to_string(),
            )
            .hint("Name the selected device (--identity), then probe again. Download mode can't tell Unisoc models apart.")
            .into());
        }
        if !opts.probe && !opts.consent_erase {
            return Err(EngineError::new(
                Code::UnlockConsentMissing,
                format!(
                    "unlocking the {} erases it, and that wasn't confirmed; nothing was run",
                    d.name
                ),
            )
            .hint("Confirm the erase warning for this device, then start the unlock again.")
            .into());
        }
        if !opts.probe && identity.is_none() {
            return Err(EngineError::new(
                Code::UnlockConsentMissing,
                "the unlock consent doesn't name the device it is for; nothing was run".to_string(),
            )
            .hint(
                "Confirm the erase warning for the connected device, then start the unlock again.",
            )
            .into());
        }
    }
    let identity = identity.unwrap_or(&d.name);

    // The external tool, resolved and hash-checked before anything else
    // is asked of the user. A dry run shows the invocation even when the
    // tool isn't present yet.
    let component = match resolve_component(d, opts) {
        Ok(c) => Some(c),
        Err(e) if opts.dry_run => {
            rep.warn(format!("{e:#}"));
            None
        }
        Err(e) => return Err(e),
    };
    let invocation = if opts.probe {
        let c = u.component.as_ref().expect("validated");
        probe_invocation(d, &format!("{}{}", c.file, opts.host.exe_suffix()))
    } else {
        match &component {
            Some(c) => c.invocation.clone(),
            None => {
                let c = u.component.as_ref().expect("validated");
                component_invocation(
                    d,
                    c,
                    opts.component_dir.as_deref().unwrap_or(Path::new(".")),
                    &format!("{}{}", c.file, opts.host.exe_suffix()),
                )
            }
        }
    };
    if opts.dry_run {
        if opts.host == Host::Windows {
            let plan = drivers::driver_fix_plan(d);
            if plan.needed() || !plan.shared.is_empty() {
                rep.info("Driver fix that would run first (with your confirmation and administrator permission):");
                for line in plan.describe(d) {
                    rep.info(format!("  {line}"));
                }
            } else {
                rep.info("Unisoc's USB driver (SPRD U2S Diag) is already the driver for download mode; no driver fix needed");
            }
        }
        rep.info(format!("Would run: {}", invocation.display()));
        rep.info(if opts.probe {
            "Dry run: the probe would capture the device in download mode, handshake and check its BootROM version, sending nothing beyond the sync byte. Nothing was run."
        } else {
            "Dry run: the device would be unlocked over Unisoc's USB driver (SPRD U2S Diag), erasing it. Nothing was run."
        });
        return Ok(UnlockResult {
            outcome: "dry_run".into(),
            verified: false,
            method: Some("spd-t820".into()),
            commands: vec![invocation.display()],
        });
    }
    let component = component.expect("resolved above when not a dry run");
    {
        let companions = component
            .companions
            .iter()
            .map(|(n, h)| format!("{n} sha256 {h}"))
            .collect::<Vec<_>>()
            .join(", ");
        if component.user_supplied {
            rep.warn(format!(
                "Running the unlock tool you chose ({}), sha256 {}; companions: {}{}",
                component.exe.display(),
                component.sha256,
                companions,
                if opts.allow_unpinned_component {
                    "; unpinned component explicitly allowed"
                } else if u.component.as_ref().is_some_and(|c| !c.pinned()) {
                    "; no version is pinned in the catalog yet"
                } else {
                    "; matches the catalog pins"
                }
            ));
        } else {
            rep.info(format!(
                "Running the unlock tool bundled with this installer ({}), sha256 {}; companions: {}",
                component.exe.display(),
                component.sha256,
                companions
            ));
        }
    }

    // Same lock as flashing: an unlock and a flash never run at once.
    // A probe may run before any build exists, so its workspace is
    // optional; when given, it holds the same lock.
    let _lock = match opts.workspace.as_deref() {
        Some(workspace) => {
            if !workspace.is_dir() {
                return Err(EngineError::new(
                    Code::BadInput,
                    format!(
                        "the workspace {} doesn't exist; build first, then unlock; nothing was run",
                        workspace.display()
                    ),
                )
                .into());
            }
            Some(job::lock_workspace(workspace)?)
        }
        None if opts.probe => None,
        None => {
            return Err(EngineError::new(
                Code::BadInput,
                "the SPD unlock needs the install workspace (it holds the workspace lock, like flashing); nothing was run".to_string(),
            )
            .into());
        }
    };

    rep.stage("unlock_driver", "Checking the USB driver");
    // Windows-only inside: on Linux/macOS this is a no-op (libusb
    // bulk, no pnputil/driver fix ever runs there); the guidance
    // below is the per-host equivalent.
    drivers::ensure_for_unlock(d, opts.host, opts.consent_driver_fix, rep)?;
    if opts.probe {
        match opts.host {
            Host::Linux => rep.info(
                "Probe over libusb; if capture fails with access denied, install the udev rule (the drivers step) and plug in again",
            ),
            Host::Macos => rep.info(
                "Probe over libusb; if macOS asks to allow the accessory to connect, allow it — the probe waits the full window",
            ),
            _ => {}
        }
    }
    if let Err(e) = check_connected(cat, d, identity) {
        // The driver step may have disabled conflicting packages;
        // no unlock follows, so re-enable them now.
        crate::drivers::restore_disabled(rep);
        return Err(e);
    }

    // Pre-arm: the tool starts waiting first, then the user plugs in, so
    // it catches the first BootROM appearance.
    if opts.probe {
        rep.stage("unlock_probe", "Probing download mode (handshake only)");
    } else {
        rep.stage("unlock_wait", "Waiting for the device");
    }
    let download_step = crate::resolve::trs(&d.guides.download_mode, &d.name)
        .into_iter()
        .next();
    if opts.probe {
        rep.prompt(
            "unlock_probe",
            "Turn it off, then plug it in when ready",
            &crate::i18n::tr(
                "Probe only: the installer captures the {device} in download mode, handshakes and checks its BootROM version, sending nothing beyond the sync byte — nothing is erased or unlocked. Only plug in the {device} you selected: download mode can't tell Unisoc models apart. Turn it completely off and unplug it. The installer is already waiting: hold the Home/Back button and, still holding it, connect the USB cable to this computer.",
            )
            .replace("{device}", &d.name),
            None,
        );
    } else {
        rep.prompt(
            "unlock_prearm",
            "Turn it off, then plug it in when ready",
            &crate::i18n::tr(
                "Unlocking erases the {device} and it will show an unlocked warning at every start-up. Back up anything you want to keep first, and charge it to at least 50%. Only plug in the {device} you selected: download mode can't tell Unisoc models apart, and unlocking a different device by mistake could damage it. Turn the {device} completely off and unplug it. The installer is already waiting: hold the Home/Back button and, still holding it, connect the USB cable to this computer. You can let go once the unlock is running, and don't unplug it until it finishes.",
            )
            .replace("{device}", &d.name),
            None,
        );
        rep.stage("unlock", "Unlocking");
    }

    // The tool asks nothing once connected, but its pre-stub identity
    // gate can still refuse, so `started` (stub stage or payload
    // evidence in its output, not mere connection) is the staging
    // line for failure wording.
    let started = Cell::new(false);
    let lock_flag = Cell::new(false);
    let already = Cell::new(false);
    let wait = RefCell::new(WindowsWait::default());
    let on_line = |line: &str| -> Result<()> {
        let l = line.trim();
        let lower = l.to_ascii_lowercase();
        if l.contains("LOCK FLAG IS: UNLOCK") {
            lock_flag.set(true);
        }
        if lower.contains("already unlocked") {
            already.set(true);
        }
        if l.starts_with("connected through Unisoc's driver") {
            // Connected is not started: the tool's identity check runs
            // next and can still refuse before the stub, so failure
            // wording stays "nothing was erased" until the stub stage.
            rep.info("Connected through Unisoc's USB driver, the same driver as flashing");
            return Ok(());
        }
        if l.starts_with("connected through libusb") && opts.host != Host::Windows {
            // Linux/macOS: libusb bulk is the native tool's transport.
            return Ok(());
        }
        if l.starts_with("stage: identity") {
            rep.info(l.to_string());
            return Ok(());
        }
        if l == "stage: stub" {
            started.set(true);
            return Ok(());
        }
        if present_at_arm(l) {
            // Already plugged in when capture armed: the tool is
            // waiting for an unplug and a fresh plug-in (stale
            // download-mode windows don't answer). Show the steps
            // again; the tool keeps waiting meanwhile.
            rep.info(
                "The device was already connected when capture started, so it is being ignored until it is unplugged and plugged in again",
            );
            rep.prompt(
                "enter_download_mode",
                download_step
                    .as_ref()
                    .map_or("Connect the device in download mode", |s| s.title.as_str()),
                download_step.as_ref().map_or("", |s| s.body.as_str()),
                None,
            );
            return Ok(());
        }
        if l.starts_with("connected through libusb") || l.contains("connected through WinUSB") {
            // Stopped as soon as the line is seen, but the tool has no
            // confirmation step, so this can't promise nothing ran.
            return Err(EngineError::new(
                Code::UnlockDriverConflict,
                "the unlock tool connected through WinUSB instead of Unisoc's USB driver (SPRD U2S Diag), so it was stopped; the tool has no confirmation step, so check the device screen before trying again — it may already be erased but isn't flashed yet".to_string(),
            )
            .hint("Let the installer disable the WinUSB driver package for the device so only Unisoc's driver matches download mode, then try again.")
            .into());
        }
        // Payload-load evidence if the connected line's wording differs
        // in this build (unconfirmed until a device run).
        if lower.contains("fdl loaded") || lower.starts_with("load_partition") {
            started.set(true);
        }
        // The same wait classification flashing uses (port in use, a
        // driver the tool can't use, connect it again).
        let effects = match wait.borrow_mut().line(line) {
            Ok(effects) => effects,
            // Once the sequence has started, stopping the tool is worse
            // than letting it finish; its result is judged at verify.
            Err(_) if started.get() => return Ok(()),
            Err(e) => return Err(e),
        };
        for e in effects {
            match e {
                WaitEffect::Info(m) => rep.info(m),
                WaitEffect::EnterDownloadMode => rep.prompt(
                    "enter_download_mode",
                    download_step
                        .as_ref()
                        .map_or("Connect the device in download mode", |s| s.title.as_str()),
                    download_step.as_ref().map_or("", |s| s.body.as_str()),
                    None,
                ),
            }
        }
        Ok(())
    };
    rep.info(if opts.probe {
        format!(
            "Probing the {}; handshake only, nothing will be erased",
            d.name
        )
    } else {
        format!("Confirmed: unlocking the {}; it will be erased", d.name)
    });
    tools::quiesce_adb(rep);
    let ran = tools::run_exe(
        &component.exe,
        &invocation,
        &component.dir,
        rep,
        on_line,
        |_| Ok(()),
    );
    if ran.is_err() || opts.probe {
        // Unlock didn't complete, or this was only a probe: no
        // install follows, re-enable now. On unlock success the
        // drivers stay disabled until the install ends.
        crate::drivers::restore_disabled(rep);
    }
    if let Err(e) = ran {
        let code = crate::error::code_of(&e).0;
        // Driver/identity refusals already say nothing was erased.
        if matches!(
            code,
            Code::UnlockDriverConflict | Code::WrongDevice | Code::DeviceNotFound | Code::Cancelled
        ) {
            return Err(e);
        }
        // A port another program held for the whole wait is named as
        // such, not as a device that never appeared: the tool retries
        // opening it until its wait runs out.
        let busy = wait
            .borrow()
            .seen
            .port_busy
            .clone()
            .map(|port| format!(" — another program is using the device's serial port ({port})"))
            .unwrap_or_default();
        if opts.probe {
            return Err(EngineError::new(
                Code::UnlockFailed,
                format!(
                    "the probe didn't finish ({e:#}); nothing was erased — a probe sends nothing beyond the sync byte{busy}"
                ),
            )
            .hint("Check the cable, USB port and driver binding, close any other program that talks to the device, rehearse the download-mode entry, then probe again.")
            .into());
        }
        if started.get() {
            return Err(EngineError::new(
                Code::UnlockFailed,
                format!(
                    "unlocking stopped after the tool connected and started its sequence ({e:#}); the {} may already be erased but isn't flashed yet",
                    d.name
                ),
            )
            .hint("Check whether the screen shows INFO: LOCK FLAG IS: UNLOCK!!!. If it does, continue to Install to write Thimsy. If it doesn't, don't keep retrying: follow the guided unlock steps or ask for help with the log file.")
            .into());
        }
        return Err(EngineError::new(
            Code::UnlockFailed,
            format!(
                "unlocking didn't finish ({e:#}); nothing was erased — the device never connected in download mode{busy}"
            ),
        )
        .hint("Check the cable and USB port, make sure no other program that talks to the device is open, charge the device to at least 50%, then try again.")
        .into());
    }

    if opts.probe {
        rep.info(format!(
            "Probe ok: the {} answered in download mode with the expected BootROM version; nothing was sent beyond the sync byte. Exit download mode (long-press Power) and boot stock to confirm it's untouched.",
            d.name
        ));
        return Ok(UnlockResult {
            outcome: "probe_ok".into(),
            verified: false,
            method: Some("spd-t820".into()),
            commands: vec![invocation.display()],
        });
    }
    rep.stage("unlock_verify", "Checking it's unlocked");
    if already.get() {
        rep.info(format!(
            "The unlock tool reported the {} was already unlocked",
            d.name
        ));
        return Ok(UnlockResult {
            outcome: "already_unlocked".into(),
            verified: true,
            method: Some("spd-t820".into()),
            commands: vec![invocation.display()],
        });
    }
    if lock_flag.get() {
        rep.prompt(
            "unlock_done",
            "Unlocked",
            &crate::i18n::tr(
                "The {device} is unlocked and erased. It will reboot — if it shows the charging screen, turn it on; when it asks to wipe, use the volume buttons to choose wipe and Power to confirm. Then unplug the cable, make sure it is off, and continue to Install to write Thimsy.",
            )
            .replace("{device}", &d.name),
            None,
        );
        return Ok(UnlockResult {
            outcome: "unlocked".into(),
            verified: true,
            method: Some("spd-t820".into()),
            commands: vec![invocation.display()],
        });
    }
    // The tool finished, but no lock-flag signal was seen: exit code
    // alone isn't success. The user confirms the on-screen flag.
    rep.prompt(
        "unlock_verify",
        "Check the screen",
        &crate::i18n::tr(
            "The unlock tool finished. The {device} will reboot — if it shows the charging screen, turn it on; when it asks to wipe, use the volume buttons to choose wipe and Power to confirm. If its screen then shows INFO: LOCK FLAG IS: UNLOCK!!!, it's unlocked: unplug the cable, make sure it is off, and confirm below. If it doesn't show that, don't continue to Install.",
        )
        .replace("{device}", &d.name),
        None,
    );
    Ok(UnlockResult {
        outcome: "unlocked_unverified".into(),
        verified: false,
        method: Some("spd-t820".into()),
        commands: vec![invocation.display()],
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::events::MemorySink;
    use std::sync::Arc;

    fn rep() -> Reporter {
        Reporter::new(Arc::new(MemorySink::default()))
    }

    fn opts(dir: &Path) -> UnlockOptions {
        UnlockOptions {
            device: "anbernic-rg-cube".into(),
            host: Host::Windows,
            workspace: Some(dir.join("ws")),
            consent_erase: true,
            identity: Some("Anbernic RG Cube".into()),
            lock_state: LockState::Locked,
            component_dir: Some(dir.join("component")),
            // The fake folder's files can't match the catalog pins.
            allow_unpinned_component: true,
            consent_driver_fix: false,
            dry_run: false,
            probe: false,
        }
    }

    /// A fake UnlockBootloader folder with the real package's shape:
    /// `spd_dump.exe` plus its companion files, running `body` after
    /// connecting through Unisoc's driver. No confirmation prompt.
    fn fake_component(dir: &Path, body: &str) {
        let comp = dir.join("component");
        std::fs::create_dir_all(&comp).unwrap();
        std::fs::create_dir_all(dir.join("ws")).unwrap();
        for name in [
            "custom_exec_no_verify_65012f48.bin",
            "fdl1-boot.bin",
            "fdl2-cboot.bin",
            "trustos_a.bin",
            "teecfg_a.bin",
            "sml_a.bin",
        ] {
            std::fs::write(comp.join(name), b"payload").unwrap();
        }
        let exe = comp.join("thimsy-unlock-t820.exe");
        std::fs::write(
            &exe,
            format!(
                "#!/bin/sh\necho \"args: $@\"\necho \"connected through Unisoc's driver (COM5)\"\n{body}\n"
            ),
        )
        .unwrap();
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            std::fs::set_permissions(&exe, std::fs::Permissions::from_mode(0o755)).unwrap();
        }
    }

    fn set_driver(state: Option<drivers::SpdDriver>) {
        drivers::test::SPD_DRIVER.with(|w| w.set(state));
    }

    fn set_devices(devices: Option<Vec<detect::UsbDevice>>) {
        detect::test::DEVICES.with(|d| *d.borrow_mut() = devices);
    }

    #[test]
    fn present_at_arm_line_is_classified() {
        // The native tool's exact log prefix (transport_winserial.c /
        // transport_libusb.c); other capture lines must not prompt.
        assert!(present_at_arm(
            "stage: capture-present-at-arm instance=USB\\VID_1782&PID_4D00\\x port=COM17 service=sprdvcom t+12ms; unplug it"
        ));
        assert!(!present_at_arm("stage: capture-absent t+900ms"));
        assert!(!present_at_arm(
            "stage: capture-first-seen instance=x port=COM17"
        ));
        assert!(!present_at_arm("connected through Unisoc's driver (COM17)"));
    }

    // The fake component is a shell script: execution tests are unix-only,
    // as in tests/tools.rs. Gate/refusal tests below run everywhere.
    #[cfg(unix)]
    #[test]
    fn spd_unlock_prompts_and_verifies_the_lock_flag() {
        let cat = Catalog::bundled().unwrap();
        let dir = tempfile::tempdir().unwrap();
        fake_component(
            dir.path(),
            "echo 'FDL loaded from fdl1-boot.bin at 0x65000800'\necho 'INFO: LOCK FLAG IS: UNLOCK!!!'",
        );
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![(0x1782, 0x4d00, None, Some("CUBE123".into()))]));
        let mut o = opts(dir.path());
        o.identity = Some("CUBE123".into());
        let r = unlock(&cat, &o, &rep()).unwrap();
        assert_eq!(r.outcome, "unlocked");
        assert!(r.verified);
        assert_eq!(
            r.commands,
            ["thimsy-unlock-t820.exe --device anbernic-rg-cube --confirm-device anbernic-rg-cube --wait 300 exec_addr 0x65012f48 fdl fdl1-boot.bin 0x65000800 fdl fdl2-cboot.bin 0xb4fffe00 fdl trustos_a.bin 0xbd05fe00 fdl teecfg_a.bin 0xbd03fe00 fdl sml_a.bin 0xbcfffe00 exec"]
        );
        set_driver(None);
        set_devices(None);
    }

    #[test]
    fn spd_unlock_gates_before_running_anything() {
        let cat = Catalog::bundled().unwrap();
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "echo 'INFO: LOCK FLAG IS: UNLOCK!!!'");
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![]));
        let code =
            |o: &UnlockOptions| crate::error::code_of(&unlock(&cat, o, &rep()).unwrap_err()).0;
        // No consent, no identity, unknown lock state, wrong host.
        let mut o = opts(dir.path());
        o.consent_erase = false;
        assert_eq!(code(&o), Code::UnlockConsentMissing);
        let mut o = opts(dir.path());
        o.identity = None;
        assert_eq!(code(&o), Code::UnlockConsentMissing);
        let mut o = opts(dir.path());
        o.lock_state = LockState::Unknown;
        assert_eq!(code(&o), Code::UnlockLockUnknown);
        let mut o = opts(dir.path());
        o.host = Host::Linux;
        assert_eq!(code(&o), Code::UnlockGuided);
        // Already unlocked is a success that runs nothing.
        let mut o = opts(dir.path());
        o.lock_state = LockState::Unlocked;
        o.consent_erase = false;
        let r = unlock(&cat, &o, &rep()).unwrap();
        assert_eq!(r.outcome, "already_unlocked");
        assert!(r.commands.is_empty());
        // No folder chosen and nothing pinned: guided refusal, even
        // though the installer's own flashing spd_dump shares the name.
        let mut o = opts(dir.path());
        o.component_dir = None;
        let e = unlock(&cat, &o, &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::UnlockComponentMissing);
        assert!(
            e.to_string().contains("no folder") || e.to_string().contains("bundled"),
            "{e}"
        );
        // A user-chosen folder that doesn't match the catalog pins is
        // refused (the fake's files can't match) unless the unpinned
        // override is explicit — which the helper sets, so clear it.
        if cat
            .device("anbernic-rg-cube")
            .unwrap()
            .guides
            .unlock
            .component
            .as_ref()
            .is_some_and(|c| c.pinned())
        {
            let mut o = opts(dir.path());
            o.allow_unpinned_component = false;
            assert_eq!(code(&o), Code::HashMismatch);
        }
        // Missing component folder contents: guided refusal, not a crash.
        let mut o = opts(dir.path());
        o.component_dir = Some(dir.path().join("empty"));
        std::fs::create_dir_all(dir.path().join("empty")).unwrap();
        assert_eq!(code(&o), Code::UnlockComponentMissing);
        // A folder missing a companion payload: refused, naming it,
        // before anything runs.
        std::fs::remove_file(dir.path().join("component/sml_a.bin")).unwrap();
        let e = unlock(&cat, &opts(dir.path()), &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::UnlockComponentMissing);
        assert!(e.to_string().contains("sml_a.bin"), "{e}");
        std::fs::write(dir.path().join("component/sml_a.bin"), b"payload").unwrap();
        // Dry run shows the invocation without consent or a device.
        let mut o = opts(dir.path());
        o.dry_run = true;
        o.consent_erase = false;
        o.identity = None;
        let r = unlock(&cat, &o, &rep()).unwrap();
        assert_eq!(r.outcome, "dry_run");
        assert!(r.commands[0].starts_with(
            "thimsy-unlock-t820.exe --device anbernic-rg-cube --confirm-device anbernic-rg-cube --wait 300 exec_addr 0x65012f48"
        ));
        assert!(r.commands[0].ends_with("fdl sml_a.bin 0xbcfffe00 exec"));
        set_driver(None);
        set_devices(None);
    }

    #[cfg(unix)]
    #[test]
    fn spd_unlock_failure_wording_depends_on_the_stage() {
        let cat = Catalog::bundled().unwrap();
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![(0x1782, 0x4d00, None, None)]));
        // Fails before connecting: nothing was erased. (The fake's
        // connected line is suppressed by failing in a subshell first
        // is not possible, so use a body that never connects: replace
        // the exe with one that only fails.)
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "exit 1");
        std::fs::write(
            dir.path().join("component/thimsy-unlock-t820.exe"),
            "#!/bin/sh\necho 'usb_send failed' >&2\nexit 1\n",
        )
        .unwrap();
        let e = unlock(&cat, &opts(dir.path()), &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::UnlockFailed);
        assert!(e.to_string().contains("nothing was erased"), "{e}");
        // Fails after connecting and starting the sequence (no
        // confirmation step exists): may be erased, not flashed.
        let dir = tempfile::tempdir().unwrap();
        fake_component(
            dir.path(),
            "echo 'FDL loaded from fdl1-boot.bin at 0x65000800'\nexit 1",
        );
        let e = unlock(&cat, &opts(dir.path()), &rep()).unwrap_err();
        assert!(e.to_string().contains("may already be erased"), "{e}");
        // Finishes without the lock flag: not taken as success.
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "echo done");
        let r = unlock(&cat, &opts(dir.path()), &rep()).unwrap();
        assert_eq!(r.outcome, "unlocked_unverified");
        assert!(!r.verified);
        set_driver(None);
        set_devices(None);
    }

    #[test]
    fn spd_unlock_refuses_wrong_driver_and_second_device() {
        let cat = Catalog::bundled().unwrap();
        set_devices(Some(vec![(0x1782, 0x4d00, None, None)]));
        // Driver conflict without driver-fix consent is refused before
        // the tool starts; nothing is removed silently.
        set_driver(Some(drivers::SpdDriver::Conflict));
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "echo should-not-run");
        let e = unlock(&cat, &opts(dir.path()), &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::UnlockConsentMissing);
        // Two download-mode devices: refused before the tool starts.
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![
            (0x1782, 0x4d00, None, None),
            (0x1782, 0x4d00, None, Some("OTHER".into())),
        ]));
        let e = unlock(&cat, &opts(dir.path()), &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::WrongDevice);
        // A serial that isn't the consented identity.
        set_devices(Some(vec![(
            0x1782,
            0x4d00,
            None,
            Some("SOMEONE-ELSE".into()),
        )]));
        let mut o = opts(dir.path());
        o.identity = Some("CUBE123".into());
        let e = unlock(&cat, &o, &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::WrongDevice);
        set_driver(None);
        set_devices(None);
    }

    #[cfg(unix)]
    #[test]
    fn spd_unlock_winusb_connection_line_stops_the_tool() {
        // A WinUSB connection line stops the tool, but with no
        // confirmation step the wording can't promise nothing ran.
        let cat = Catalog::bundled().unwrap();
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![(0x1782, 0x4d00, None, None)]));
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "echo should-not-run");
        std::fs::write(
            dir.path().join("component/thimsy-unlock-t820.exe"),
            "#!/bin/sh\necho 'connected through libusb'\nsleep 5\n",
        )
        .unwrap();
        let e = unlock(&cat, &opts(dir.path()), &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::UnlockDriverConflict);
        assert!(e.to_string().contains("may already be erased"), "{e}");
        set_driver(None);
        set_devices(None);
    }

    #[cfg(unix)]
    #[test]
    fn spd_unlock_identity_abort_says_nothing_erased() {
        // The tool connected, then its pre-stub identity check refused
        // (exit 10): connected is not started, so the wording must not
        // claim the device may be erased.
        let cat = Catalog::bundled().unwrap();
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "exit 10");
        std::fs::write(
            dir.path().join("component/thimsy-unlock-t820.exe"),
            "#!/bin/sh\necho \"connected through Unisoc's driver (COM5)\"\necho 'stage: identity bootrom_ver=\"SPRD4:AutoD\" selected=anbernic-rg-cube'\necho 'error: identity: refusing' >&2\nexit 10\n",
        )
        .unwrap();
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![(0x1782, 0x4d00, None, None)]));
        let e = unlock(&cat, &opts(dir.path()), &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::UnlockFailed);
        assert!(e.to_string().contains("nothing was erased"), "{e}");
        assert!(!e.to_string().contains("may already be erased"), "{e}");
        set_driver(None);
        set_devices(None);
    }

    #[cfg(unix)]
    #[test]
    fn spd_unlock_busy_port_is_named_not_a_missing_device() {
        // The tool retries a held port for its whole wait, then gives
        // up: the error names the busy port, and the busy line alone
        // doesn't stop the wait early (the tool's own exit does).
        let cat = Catalog::bundled().unwrap();
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "exit 1");
        std::fs::write(
            dir.path().join("component/thimsy-unlock-t820.exe"),
            "#!/bin/sh\necho 'serial port COM5 is in use by another program'\necho 'serial port COM5 is in use by another program'\nexit 1\n",
        )
        .unwrap();
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![(0x1782, 0x4d00, None, None)]));
        let e = unlock(&cat, &opts(dir.path()), &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::UnlockFailed);
        assert!(
            e.to_string()
                .contains("another program is using the device's serial port (COM5)"),
            "{e}"
        );
        assert!(e.to_string().contains("nothing was erased"), "{e}");
        set_driver(None);
        set_devices(None);
    }

    #[cfg(unix)]
    #[test]
    fn spd_probe_handshakes_without_consent_or_sequence() {
        // Probe: no erase consent, unknown lock state, no workspace —
        // but identity must name the device, and the tool gets
        // --probe with no sequence tokens.
        let cat = Catalog::bundled().unwrap();
        let dir = tempfile::tempdir().unwrap();
        fake_component(
            dir.path(),
            "echo 'stage: identity bootrom_ver=\"SPRD3\" selected=anbernic-rg-cube'\necho 'stage: probe-ok'",
        );
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![(0x1782, 0x4d00, None, None)]));
        let mut o = opts(dir.path());
        o.probe = true;
        o.consent_erase = false;
        o.lock_state = LockState::Unknown;
        o.workspace = None;
        let r = unlock(&cat, &o, &rep()).unwrap();
        assert_eq!(r.outcome, "probe_ok");
        assert!(!r.verified);
        assert_eq!(
            r.commands,
            ["thimsy-unlock-t820.exe --probe --device anbernic-rg-cube --confirm-device anbernic-rg-cube --wait 300"]
        );
        // Identity is still required and must name this device.
        let mut o2 = o.clone();
        o2.identity = None;
        assert_eq!(
            crate::error::code_of(&unlock(&cat, &o2, &rep()).unwrap_err()).0,
            Code::UnlockConsentMissing
        );
        let mut o3 = o.clone();
        o3.identity = Some("Anbernic RG556".into());
        assert_eq!(
            crate::error::code_of(&unlock(&cat, &o3, &rep()).unwrap_err()).0,
            Code::WrongDevice
        );
        // Probe failure (identity abort) says nothing was erased.
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "exit 10");
        let mut o4 = opts(dir.path());
        o4.probe = true;
        o4.consent_erase = false;
        let e = unlock(&cat, &o4, &rep()).unwrap_err();
        assert!(e.to_string().contains("nothing was erased"), "{e}");
        // Dry-run probe shows the probe command, runs nothing.
        let mut o5 = o.clone();
        o5.dry_run = true;
        o5.identity = None;
        let r = unlock(&cat, &o5, &rep()).unwrap();
        assert_eq!(r.outcome, "dry_run");
        assert!(r.commands[0].contains("--probe"), "{}", r.commands[0]);
        assert!(!r.commands[0].contains("exec_addr"), "{}", r.commands[0]);
        set_driver(None);
        set_devices(None);
    }

    #[cfg(unix)]
    #[test]
    fn probe_bypasses_host_membership_only() {
        // Per-host validation: the probe runs on Linux/macOS even
        // though the catalog claims Windows only, needing only the
        // tool (no payloads beside it, as packaged there); the full
        // unlock on those hosts stays guided-refused, and Android
        // (no tool build) gets no probe either.
        let cat = Catalog::bundled().unwrap();
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![(0x1782, 0x4d00, None, None)]));
        for host in [Host::Linux, Host::Macos] {
            let dir = tempfile::tempdir().unwrap();
            fake_component(dir.path(), "echo 'stage: probe-ok'");
            let comp = dir.path().join("component");
            std::fs::copy(
                comp.join("thimsy-unlock-t820.exe"),
                comp.join("thimsy-unlock-t820"),
            )
            .unwrap();
            for name in [
                "custom_exec_no_verify_65012f48.bin",
                "fdl1-boot.bin",
                "fdl2-cboot.bin",
                "trustos_a.bin",
                "teecfg_a.bin",
                "sml_a.bin",
            ] {
                std::fs::remove_file(comp.join(name)).unwrap();
            }
            let mut o = opts(dir.path());
            o.host = host;
            o.probe = true;
            o.consent_erase = false;
            o.lock_state = LockState::Unknown;
            o.workspace = None;
            // Dry-run probe allowed off-Windows.
            let mut dry = o.clone();
            dry.dry_run = true;
            let r = unlock(&cat, &dry, &rep()).unwrap();
            assert_eq!(r.outcome, "dry_run", "{host:?}");
            assert_eq!(
                r.commands,
                ["thimsy-unlock-t820 --probe --device anbernic-rg-cube --confirm-device anbernic-rg-cube --wait 300"],
                "{host:?}"
            );
            // Real probe allowed, payloads absent.
            let r = unlock(&cat, &o, &rep()).unwrap();
            assert_eq!(r.outcome, "probe_ok", "{host:?}");
            // Identity still required off-Windows.
            let mut no_id = o.clone();
            no_id.identity = None;
            assert_eq!(
                crate::error::code_of(&unlock(&cat, &no_id, &rep()).unwrap_err()).0,
                Code::UnlockConsentMissing,
                "{host:?}"
            );
            // Full unlock still guided-refused off-Windows.
            let mut full = opts(dir.path());
            full.host = host;
            assert_eq!(
                crate::error::code_of(&unlock(&cat, &full, &rep()).unwrap_err()).0,
                Code::UnlockGuided,
                "{host:?}"
            );
        }
        // Android: no probe.
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "echo should-not-run");
        let mut o = opts(dir.path());
        o.host = Host::Android;
        o.probe = true;
        o.consent_erase = false;
        assert_eq!(
            crate::error::code_of(&unlock(&cat, &o, &rep()).unwrap_err()).0,
            Code::UnlockGuided
        );
        set_driver(None);
        set_devices(None);
    }

    #[test]
    fn probe_refused_for_non_spd_devices() {
        let cat = Catalog::bundled().unwrap();
        let dir = tempfile::tempdir().unwrap();
        for d in &cat.devices {
            if d.guides.unlock.method.as_deref() == Some("spd-t820") {
                continue;
            }
            let mut o = opts(dir.path());
            o.device = d.id.clone();
            o.identity = Some(d.name.clone());
            o.probe = true;
            let e = unlock(&cat, &o, &rep()).unwrap_err();
            assert_eq!(crate::error::code_of(&e).0, Code::BadInput, "{}: {e}", d.id);
        }
    }

    #[test]
    fn non_t820_devices_cannot_reach_the_t820_tool() {
        // Every catalog device outside the six: unlock() is guided,
        // not-needed, or fastboot — never spd-t820 — even with full
        // consent and a component folder offered.
        let cat = Catalog::bundled().unwrap();
        let dir = tempfile::tempdir().unwrap();
        fake_component(dir.path(), "echo should-not-run");
        set_driver(Some(drivers::SpdDriver::Sprdvcom));
        set_devices(Some(vec![]));
        for d in &cat.devices {
            if T820_UNLOCK_DEVICE_IDS.contains(&d.id.as_str()) {
                continue;
            }
            assert_ne!(
                d.guides.unlock.method.as_deref(),
                Some("spd-t820"),
                "{}",
                d.id
            );
            if d.guides.unlock.method.as_deref() == Some("fastboot") {
                continue; // would run fastboot; method assertion above is the guard
            }
            let mut o = opts(dir.path());
            o.device = d.id.clone();
            o.identity = Some(d.name.clone());
            match unlock(&cat, &o, &rep()) {
                Ok(r) => {
                    assert_eq!(r.outcome, "not_needed", "{}", d.id);
                    assert!(r.commands.is_empty(), "{}", d.id);
                }
                Err(e) => assert_eq!(
                    crate::error::code_of(&e).0,
                    Code::UnlockGuided,
                    "{}: {e}",
                    d.id
                ),
            }
        }
        // Consent naming a different device refuses before the tool.
        let mut o = opts(dir.path());
        o.identity = Some("Anbernic RG556".into());
        let e = unlock(&cat, &o, &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::WrongDevice);
        set_driver(None);
        set_devices(None);
    }

    #[test]
    fn automated_never_means_fastboot_for_spd_devices() {
        // The route hazard from the design review: flipping an spd device
        // to automated must not reach `fastboot flashing unlock`. The
        // Cube dispatches to spd-t820 (here: refused for missing consent,
        // before any tool runs), and catalog validation refuses a
        // fastboot method on an spd device outright (tests/catalog.rs).
        let cat = Catalog::bundled().unwrap();
        let dir = tempfile::tempdir().unwrap();
        let mut o = opts(dir.path());
        o.consent_erase = false;
        let e = unlock(&cat, &o, &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&e).0, Code::UnlockConsentMissing);
    }
}
