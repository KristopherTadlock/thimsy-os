// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Update: System Update (linux/docs/update.md; DECISIONS.md CU-UPDATER), the session's side of thimsy-update.
//!
//! - Verb "update:<path>", and "update" alone, which takes the path from [`PACKAGE_KEY`] (or, when that is empty
//!   because the path is longer than a key holds, from the first line of [`PREPARED_SOURCE`], which Nano's Linux
//!   Updater writes when it prepares the file): Nano's System Update writes that key and sys.gammaos.ota.prestage=1,
//!   the key Android's init starts its flasher on; Nano's Linux control-key row (controlkeys.d/ota.inc) turns that into
//!   this verb. The module runs "thimsy-update apply <path>", which checks the file, saves a copy of the running system
//!   on the games drive and writes the new boot image into the spare half of its pair; the start system does the rest
//!   at the next start. With [`NO_BACKUP_KEY`]=1 (Nano's question "Install without a way back?" was answered with yes;
//!   read and cleared here) it runs "apply --without-backup <path>". thimsy-update writes [`STATE_KEY`] and
//!   [`PROGRESS_KEY`] as it goes; one apply at a time. While it runs, and until the restart that follows
//!   ([`RESTART_WAIT`] at most), a sleep becomes a doze (the screen goes off, the card keeps being written).
//! - The menu's first frame on the screen ([`MENU_SHOWN_KEY`]=1, which Nano's display raises once its first flip has
//!   landed), once per session: on a boot that is no trial "thimsy-update settle" ends an update that is over (its
//!   files on the games drive, the spare boot entry) and says how it went in sys.thimsy.update.result. The drives are
//!   checked and mounted at about that time, so the games drive may not be there yet: thimsy-update then exits with
//!   [`FILES_LEFT`], and "settle" runs once more at each change of the drives until the files are gone. A boot with no
//!   update behind it runs it once, whatever the drives do.
//! - On a trial boot (thimsy.slot=next on the command line, which boot.cmd adds) "thimsy-update commit" makes the new
//!   system the card's, but not at the menu: drivers and services start after it (rcD), and one that brings the system
//!   down there must leave a trial that falls back. The commit comes once the menu has shown, rcD and the late drivers
//!   have finished (their marks in /run/thimsy/boot) and [`QUIET`] more has passed; or at a power-off or reboot after
//!   both, which waits for it. Without the menu, or without those marks, a trial is never committed. Not
//!   sys.thimsy.nano.first_frame, which only says that Nano has lit the screen: a system whose menu never comes would
//!   have been kept. The commit runs while the system is in use, so a sleep asked for meanwhile becomes a doze too: a
//!   card whose slots are being changed is not suspended.
//! - A Nano that crashes on a trial boot ([`NANO_CRASHES_KEY`], which the session counts: a fatal signal with no game
//!   running) starts the wait again, and from then on a switch-off keeps nothing by itself. The third crash restarts
//!   the device, which uses up one of the trial's tries: a new version whose menu cannot stay goes back to the old one
//!   without the player doing anything. A menu that ends for a game, or that the session ends, has not crashed.
//!
//! A child that dies without writing its state (a crash, a signal) leaves "failed:crashed", so Nano's progress screen
//! never waits for ever.

use std::fs;

use thimsy_base::number::{self, Pieces};
use thimsy_base::{atomic_file, boot_marks, show};

use crate::core::Ms;
use crate::core::late_drivers::late_drivers_pending;
use crate::core::module::{
    Answer, Context, Declarations, Module, Request, SpawnSpec, ok, refuse,
};
use crate::core::usb_gadget::VOLUMES_SERIAL_KEY;
use crate::io::proc::exit_code;
use crate::io::run_paths::read_regular_in;

pub fn make() -> Box<dyn Module> {
    Box::new(Update::default())
}

pub const PACKAGE_KEY: &str = "sys.gammaos.ota.package";
pub const PREPARED_SOURCE: &str = "/run/thimsy/update/source";
/// A path, and a line Nano keeps for itself; a longer file is refused.
const PREPARED_SOURCE_MAX: usize = 8192;
pub const STATE_KEY: &str = "sys.thimsy.update.state";
pub const PROGRESS_KEY: &str = "sys.thimsy.update.progress";
pub const MENU_SHOWN_KEY: &str = "sys.thimsy.nano.menu_shown";
pub const NO_BACKUP_KEY: &str = "sys.thimsy.update.nobackup";
/// The session's, since the boot
pub const NANO_CRASHES_KEY: &str = "sys.thimsy.nano.crashes";
/// On a trial boot
const MOST_CRASHES: i32 = 3;
/// The exit status of a settle or commit that did not find the games drive
pub const FILES_LEFT: i32 = 3;
/// How long the system runs on after the last of them before a trial is kept
pub const QUIET: Ms = 10_000;
/// How often the services' marks are looked for until then (on a trial boot only)
pub const MARKS_POLL: Ms = 1000;
/// How long a shutdown waits for a commit
pub const COMMIT_WAIT: Ms = 10_000;
/// For the restart that Nano asks for once the state is "ready"
pub const RESTART_WAIT: Ms = 60_000;
pub const LOG_FILE: &str = "/run/thimsy/log/update.log";
pub const TOOL: &str = "/usr/libexec/thimsy/thimsy-update";

/// After that many looks without the services' marks the log says so.
const PATIENT_LOOKS: u32 = 60;

const TIMER_MARKS: i32 = 1;
const TIMER_QUIET: i32 = 2;
const TIMER_RESTART: i32 = 3;

/// A path Nano may hand over: absolute, under /storage/ (the data partition's emulated/0 or a drive), no "." or ".." in
/// it, ending as an update file does (tools/mkupdate.py, Nano's Linux Updater's scan).
pub fn acceptable_path(path: &[u8]) -> bool {
    let inside = path.strip_prefix(b"/storage/");
    let Some(inside) = inside.filter(|inside| inside.ends_with(b".update.tar")) else {
        return false;
    };
    let mut parts = inside.split(|c| *c == b'/');
    inside != b".update.tar"
        && !path.contains(&b'\n')
        && !path.contains(&0)
        && !parts.any(|part| matches!(part, b"" | b"." | b".."))
}

/// "thimsy.slot=next" is a word of the kernel command line.
pub fn trial_boot(command_line: &[u8]) -> bool {
    let mut words = Pieces(command_line);
    std::iter::from_fn(|| words.word()).any(|word| word == b"thimsy.slot=next")
}

/// The first line of a file that names an update file ([`PREPARED_SOURCE`], and the Programs module's), which Nano's
/// Linux Updater leaves in its own folder. Nano's user can put anything under that name, and the session reads it as
/// root: a link is not followed and a FIFO not waited on (io/run_paths.rs), so neither another file's text nor a held
/// loop comes of it.
pub fn source_named_in(ctx: &Context, file: &str) -> Result<Vec<u8>, String> {
    let (dir, name) = file.rsplit_once('/').unwrap_or_default();
    let mut text = read_regular_in(&ctx.path(dir), name.as_bytes(), PREPARED_SOURCE_MAX)?;
    let end = text.iter().position(|c| *c == b'\n');
    text.truncate(end.unwrap_or(text.len()));
    Ok(text)
}

/// [`PREPARED_SOURCE`]'s; empty when it cannot be read, which is logged.
fn prepared_source(ctx: &Context) -> Vec<u8> {
    source_named_in(ctx, PREPARED_SOURCE).unwrap_or_else(|why| {
        ctx.log(format!("update: no prepared source: {why}"));
        Vec::new()
    })
}

/// rcD has run its last script, and the drivers it left to the background have loaded. The marks themselves, not the
/// session's sys.thimsy.boot.deferred_done: that key is also set when rcD could not start or did not end, so that
/// nothing waits for it for ever.
fn services_done(ctx: &Context) -> bool {
    let mark = format!("{}/{}", boot_marks::DIR, boot_marks::DEFERRED_DONE);
    ctx.sysfs().exists(mark) && !late_drivers_pending(ctx.sysfs())
}

fn set_state(ctx: &Context, state: &str) {
    ctx.set(STATE_KEY, state);
}

fn tool(ctx: &Context, step: &str) -> SpawnSpec {
    let mut spec = SpawnSpec::new([ctx.tool(TOOL), step.into()]);
    spec.log_file = ctx.path(LOG_FILE);
    spec
}

#[derive(Default)]
struct Update {
    /// This boot is an update's trial.
    trial: bool,
    /// A trial's commit has begun.
    keeping: bool,
    /// Of Nano, on this boot
    crashes: i32,
    /// The menu has shown, and what follows it was begun.
    boot_step_done: bool,
    /// For the services' marks, without finding them
    looks: u32,
    /// A trial boot whose menu has shown and whose commit has not begun
    trial_open: bool,
    /// The update's files are still on the games drive.
    files_left: bool,
    /// Since the last step began
    drives_changed: bool,
    /// An update is written and Nano has not restarted the device yet.
    restart_due: bool,
    /// thimsy-update apply runs.
    applying: bool,
    /// thimsy-update settle or commit runs.
    settling: bool,
}

impl Update {
    fn apply(&mut self, ctx: &Context, path: &[u8]) -> Answer {
        set_state(ctx, "checking");
        ctx.set(PROGRESS_KEY, "0");
        let mut spec = tool(ctx, "apply");
        if ctx.is_on(NO_BACKUP_KEY) {
            spec.argv.push("--without-backup".into());
        }
        ctx.set(NO_BACKUP_KEY, ""); // the answer was for this one
        spec.argv.push(ctx.path(path));
        let started = ctx.spawn_then::<Self>(spec, |module, ctx, _, status| {
            module.applied(ctx, exit_code(status));
        });
        if started.is_none() {
            set_state(ctx, "failed:crashed");
            return refuse("could not start thimsy-update");
        }
        self.applying = true;
        self.restart_due = false;
        ctx.cancel_timer(TIMER_RESTART);
        ctx.doze_reason_changed();
        ctx.log(format!("writing the update {}", show(path)));
        ok()
    }

    fn applied(&mut self, ctx: &Context, code: i32) {
        self.applying = false;
        ctx.doze_reason_changed();
        let state = || ctx.value(STATE_KEY);
        if code == 0 && state() == b"ready" {
            // Nano asks for the restart next. A doze that ended here would suspend before it can.
            self.restart_due = true;
            ctx.set_timer_in(TIMER_RESTART, RESTART_WAIT);
            ctx.log("update written; it is installed at the next start");
            return;
        }
        if !state().starts_with(b"failed:") {
            set_state(ctx, "failed:crashed");
        }
        let state = state();
        ctx.log(format!(
            "thimsy-update apply exited {code} ({})",
            show(&state)
        ));
    }

    /// Once per session, once the menu shows: settle, or begin a trial boot's wait for its commit.
    fn boot_step(&mut self, ctx: &Context) {
        if std::mem::replace(&mut self.boot_step_done, true) {
            return;
        }
        if self.trial {
            self.trial_open = true;
            ctx.set_timer_in(TIMER_MARKS, 0);
        } else {
            self.run_step(ctx, "settle");
        }
    }

    fn nano_crashed(&mut self, ctx: &Context, crashes: i32) {
        if crashes <= self.crashes {
            return;
        }
        self.crashes = crashes;
        if crashes == MOST_CRASHES {
            ctx.log(format!(
                "this boot is an update's trial and the menu has crashed {crashes} times: restarting"
            ));
            ctx.request("reboot");
        } else if self.trial_open {
            ctx.log("this boot is an update's trial and the menu has crashed: the wait starts again");
            ctx.cancel_timer(TIMER_QUIET);
            ctx.set_timer_in(TIMER_MARKS, MARKS_POLL);
        }
    }

    fn commit(&mut self, ctx: &Context) {
        if !std::mem::take(&mut self.trial_open) {
            return;
        }
        self.keeping = true;
        ctx.cancel_timer(TIMER_MARKS);
        ctx.cancel_timer(TIMER_QUIET);
        ctx.log("this boot is an update's trial: committing it");
        self.run_step(ctx, "commit");
    }

    /// The last step left the update's files on the games drive, and the drives have changed since it began.
    fn clear_files(&mut self, ctx: &Context) {
        if self.files_left && self.drives_changed && !self.settling && !self.applying {
            self.run_step(ctx, "settle");
        }
    }

    fn run_step(&mut self, ctx: &Context, step: &'static str) {
        self.files_left = false;
        self.drives_changed = false;
        let started = ctx.spawn_then::<Self>(tool(ctx, step), move |module, ctx, _, status| {
            module.settling = false;
            ctx.doze_reason_changed();
            ctx.request("programs:look"); // the other version's files may have gone
            let code = exit_code(status);
            if code == FILES_LEFT {
                module.files_left = true;
                module.clear_files(ctx);
            } else if code != 0 {
                ctx.log(format!("thimsy-update {step} exited {code}"));
            }
        });
        if started.is_none() {
            ctx.log(format!("could not start thimsy-update {step}"));
            return;
        }
        self.settling = true;
        ctx.doze_reason_changed();
    }
}

impl Module for Update {
    fn name(&self) -> &'static str {
        "Update"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb("update")
            .watch(MENU_SHOWN_KEY)
            .watch(NANO_CRASHES_KEY)
            .watch(VOLUMES_SERIAL_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        let command_line = atomic_file::read(&ctx.path("/proc/cmdline"));
        self.trial = trial_boot(&command_line.unwrap_or_default());
        self.crashes = number::int(&ctx.value(NANO_CRASHES_KEY));
        // A session that starts again after the menu showed still settles or commits once.
        if ctx.is_on(MENU_SHOWN_KEY) {
            self.boot_step(ctx);
        }
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        match key {
            MENU_SHOWN_KEY if value == b"1" => self.boot_step(ctx),
            VOLUMES_SERIAL_KEY => {
                self.drives_changed = true;
                self.clear_files(ctx);
            }
            NANO_CRASHES_KEY if self.trial && !self.keeping => {
                self.nano_crashed(ctx, number::int(value));
            }
            _ => {}
        }
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        if id == TIMER_QUIET {
            self.commit(ctx);
            return;
        }
        if id == TIMER_RESTART {
            self.restart_due = false;
            ctx.doze_reason_changed();
            return;
        }
        if !services_done(ctx) {
            self.looks = self.looks.saturating_add(1);
            if self.looks == PATIENT_LOOKS {
                ctx.log("this boot is an update's trial and its services have not finished yet: it is not kept");
            }
            ctx.set_timer_in(TIMER_MARKS, MARKS_POLL);
            return;
        }
        ctx.log("this boot is an update's trial: the services have started, it is kept in 10 s");
        ctx.set_timer_in(TIMER_QUIET, QUIET);
    }

    /// A clean switch-off once the services have started keeps the update too: a user who only looks at the new system
    /// for a moment did see it work. One before that, or after a crash of the menu, costs a try.
    fn before_shutdown(&mut self, ctx: &Context) -> Ms {
        if self.trial_open && self.crashes == 0 && services_done(ctx) {
            self.commit(ctx);
        }
        if self.settling { COMMIT_WAIT } else { 0 }
    }

    fn holds_shutdown(&mut self, _ctx: &Context) -> bool {
        self.settling
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        // The running apply keeps writing the state; a second request leaves it alone.
        if self.applying {
            return refuse("an update is being written");
        }
        // Every other refusal writes a reason Nano knows, so its progress screen says it at once instead of waiting out
        // its queued timeout (linux/docs/update.md, Reasons).
        let mut path = request.arg.clone();
        if path.is_empty() {
            path = ctx.value(PACKAGE_KEY);
        }
        // A path from the request or the key is the asker's own text and is named in the answer. One from the file is
        // not: the answer goes to a key every user can read.
        let from_file = path.is_empty();
        if from_file {
            path = prepared_source(ctx);
        }
        let named = |before: &str| {
            if from_file {
                String::new()
            } else {
                format!("{before}{}", show(&path))
            }
        };
        if !acceptable_path(&path) {
            set_state(ctx, "failed:nofile");
            return refuse(format!("not an update file under /storage{}", named(": ")));
        }
        let about = fs::metadata(thimsy_base::path(&ctx.path(&path)));
        if !about.is_ok_and(|about| about.is_file()) {
            set_state(ctx, "failed:nofile");
            return refuse(format!("no file{}", named(" ")));
        }
        if self.settling {
            set_state(ctx, "failed:busy");
            return refuse("the last update is still being settled");
        }
        self.apply(ctx, &path)
    }

    fn doze_reason(&mut self, _ctx: &Context) -> Option<String> {
        if self.applying {
            Some("a system update is being written".into())
        } else if self.restart_due {
            Some("a system update waits for the restart".into())
        } else {
            self.settling
                .then(|| "a system update is being settled".into())
        }
    }
}
