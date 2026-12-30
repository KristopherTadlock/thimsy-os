// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Update: the update verb (with a path, and without one from sys.gammaos.ota.package), the paths it refuses, one apply
//! at a time, the doze while it writes, a child that dies without its state, and the boot step once the menu shows
//! (settle, or on a trial boot the commit after the late drivers, rcD and ten more seconds, or at a switch-off after
//! them; once per session). thimsy-update's own work on images and a GPT has its tests in its own crate; here the
//! children are recorded, not run.

use std::os::unix::fs::symlink;

use thimsy_base::boot_marks::{self, DEFERRED_DONE, DEFERRED_DONE_KEY};

use crate::core::Ms;
use crate::core::usb_gadget::VOLUMES_SERIAL_KEY;
use crate::io::sys::make_fifo;
use crate::modules::update::*;
use crate::testing::{Rig, text};

const FILE: &str = "/storage/THIMSY/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar";
const TRIAL: &str = "console=ttyS2 root=PARTUUID=abc thimsy.slot=next\n";

struct UpdateRig(Rig);

impl std::ops::Deref for UpdateRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.0
    }
}

impl UpdateRig {
    /// A plain boot, not started.
    fn new() -> Self {
        let rig = Rig::of(make(), "{}");
        rig.write("/proc/cmdline", "console=ttyS2 root=PARTUUID=abc\n");
        rig.write(FILE, "tar");
        rig.set(MENU_SHOWN_KEY, "0");
        Self(rig)
    }

    fn started() -> Self {
        let rig = Self::new();
        rig.start();
        rig
    }

    /// A trial boot, not started.
    fn trial() -> Self {
        let rig = Self::new();
        rig.write("/proc/cmdline", TRIAL);
        rig
    }

    /// Its menu comes on the panel.
    fn show_menu(&self) {
        self.start();
        self.set_key(MENU_SHOWN_KEY, "1");
        self.host.tick();
    }

    /// The clock moves on in the session's own steps, and the timers that came due run.
    fn steps_of_time(&self, time: Ms) {
        for _ in 0..time / 500 {
            self.advance(500);
        }
        self.advance(time % 500);
    }

    fn mark(&self, name: &str) {
        self.write(&format!("{}/{name}", boot_marks::DIR), "3.00\n");
    }

    /// Nano has crashed so often.
    fn crashed(&self, count: u32) {
        self.set_key(NANO_CRASHES_KEY, &count.to_string());
    }

    /// The session's list of drives has changed once more.
    fn drives_change(&self) {
        let serial: u32 = self.value(VOLUMES_SERIAL_KEY).parse().unwrap_or(0);
        self.set_key(VOLUMES_SERIAL_KEY, &(serial + 1).to_string());
    }

    /// What thimsy-update was started for.
    fn steps(&self) -> Vec<String> {
        let spawned = self.spawned();
        spawned.iter().map(|spec| text(&spec.argv[1])).collect()
    }

    fn apply(&self, number: u32) -> String {
        self.ask(&format!("{number}:update:{FILE}"))
    }

    fn state(&self) -> String {
        self.value(STATE_KEY)
    }

    fn doze(&self) -> Option<String> {
        self.host.doze_reason()
    }
}

#[test]
fn only_update_files_under_storage() {
    for good in [
        "/storage/THIMSY/thimsy-linux-1-x.update.tar",
        "/storage/emulated/0/Download/a.update.tar",
    ] {
        assert!(acceptable_path(good.as_bytes()), "{good}");
    }
    for bad in [
        "/storage/THIMSY/a.zip",
        "/tmp/a.update.tar",
        "/storage/../dev/a.update.tar",
        "/storage/THIMSY//a.update.tar",
        "storage/a.update.tar",
        "/storage/.update.tar",
    ] {
        assert!(!acceptable_path(bad.as_bytes()), "{bad}");
    }
    assert!(trial_boot(b"console=ttyS2 thimsy.slot=next quiet"));
    assert!(!trial_boot(b"thimsy.slot=nextish"));
}

#[test]
fn the_verb_runs_one_apply_and_dozes_while_it_writes() {
    let rig = UpdateRig::started();
    assert_eq!(rig.apply(5), "ok");
    let spawned = rig.spawned();
    assert_eq!(spawned.len(), 1);
    let argv: Vec<_> = spawned[0].argv.iter().map(text).collect();
    let file = text(rig.root().at(FILE));
    let tool = "/tools//usr/libexec/thimsy/thimsy-update";
    assert_eq!(argv, [tool, "apply", &file]);
    assert_eq!(spawned[0].log_file, rig.root().at(LOG_FILE));
    assert_eq!(rig.state(), "checking");
    assert_eq!(rig.value(PROGRESS_KEY), "0");
    let why = "Update: a system update is being written";
    assert_eq!(rig.doze().as_deref(), Some(why));
    // A second request while it runs is refused and leaves the running apply's state alone, even with a path that would
    // be refused on its own.
    rig.set(STATE_KEY, "writing");
    assert!(rig.apply(6).starts_with("error:"));
    assert!(rig.ask("16:update:/etc/passwd").starts_with("error:"));
    assert_eq!(rig.spawned().len(), 1);
    assert_eq!(rig.state(), "writing");
    // thimsy-update writes "ready" itself and exits 0.
    rig.set(STATE_KEY, "ready");
    assert!(rig.finish(0, 0));
    assert_eq!(rig.state(), "ready");
    assert!(rig.doze_changes.get() >= 2);
}

/// Power was pressed while the update was prepared: the doze must not end in a suspend in the moment before Nano asks
/// for the restart. A Nano that never asks does not keep the device up for good.
#[test]
fn a_written_update_holds_the_doze_until_the_restart() {
    let rig = UpdateRig::started();
    assert_eq!(rig.apply(5), "ok");
    rig.set(STATE_KEY, "ready");
    assert!(rig.finish(0, 0));
    let why = Some("Update: a system update waits for the restart");
    assert_eq!(rig.doze().as_deref(), why);
    rig.steps_of_time(RESTART_WAIT - 1000);
    assert_eq!(rig.doze().as_deref(), why);
    let before = rig.doze_changes.get();
    rig.steps_of_time(1000);
    assert_eq!(rig.doze(), None);
    assert_eq!(rig.doze_changes.get(), before + 1);
}

#[test]
fn a_failed_update_holds_no_doze() {
    let rig = UpdateRig::started();
    assert_eq!(rig.apply(5), "ok");
    rig.set(STATE_KEY, "failed:io");
    assert!(rig.finish(0, 1));
    assert_eq!(rig.doze(), None);
}

#[test]
fn the_bare_verb_takes_nanos_package_key() {
    let rig = UpdateRig::started();
    rig.set(PACKAGE_KEY, FILE);
    assert_eq!(rig.ask("7:update"), "ok");
    let spawned = rig.spawned();
    assert_eq!(spawned.len(), 1);
    assert_eq!(spawned[0].argv[2], rig.root().at(FILE));
}

#[test]
fn with_no_key_the_bare_verb_reads_nanos_prepared_source() {
    let rig = UpdateRig::started();
    rig.write(PREPARED_SOURCE, format!("{FILE}\n"));
    assert_eq!(rig.ask("15:update"), "ok");
    let spawned = rig.spawned();
    assert_eq!(spawned.len(), 1);
    assert_eq!(spawned[0].argv[2], rig.root().at(FILE));
}

/// Nano's user owns /run/thimsy/update and the session reads the name as root: a link there is not followed (its
/// target's first line never reaches the answer, which every user can read), and a FIFO is not waited on.
#[test]
fn the_prepared_source_is_read_only_as_a_regular_file_and_never_echoed() {
    let rig = UpdateRig::started();
    let not_one = "error:not an update file under /storage";
    let source = rig.root().at(PREPARED_SOURCE);
    let link_to = |name: &str| {
        rig.remove(PREPARED_SOURCE);
        let target = rig.root().at(name);
        symlink(thimsy_base::path(&target), thimsy_base::path(&source)).expect("a link");
    };
    let secret = "the-secret-first-line-of-a-file-only-root-reads\n";
    rig.write("/root-only", secret);
    rig.write(PREPARED_SOURCE, "x"); // makes the folder
    link_to("/root-only");
    rig.set(STATE_KEY, "queued");
    assert_eq!(rig.ask("20:update"), not_one);
    assert_eq!(rig.state(), "failed:nofile");

    // A link to a real update file is refused too: the name itself must be the file.
    rig.write("/elsewhere", format!("{FILE}\n"));
    link_to("/elsewhere");
    assert_eq!(rig.ask("21:update"), not_one);

    // A FIFO nobody writes: a plain open would never return.
    rig.remove(PREPARED_SOURCE);
    make_fifo(&source, 0o644).expect("a FIFO");
    assert_eq!(rig.ask("22:update"), not_one);

    // What the file says is not in the answer, whatever it is; the asker's own path still is.
    rig.remove(PREPARED_SOURCE);
    rig.write(PREPARED_SOURCE, "/etc/shadow-or-anything\n");
    assert_eq!(rig.ask("23:update"), not_one);
    rig.write(PREPARED_SOURCE, "/storage/THIMSY/missing.update.tar\n");
    assert_eq!(rig.ask("24:update"), "error:no file");
    let named = format!("{not_one}: /etc/passwd");
    assert_eq!(rig.ask("25:update:/etc/passwd"), named);
    assert!(rig.spawned().is_empty());
    assert!(rig.logged("no prepared source"));
}

#[test]
fn refused_paths_start_nothing_and_say_nofile() {
    let rig = UpdateRig::started();
    // Each refusal writes failed:nofile, so Nano shows it at once instead of its queued timeout.
    for (request, answer) in [
        (
            "8:update:/storage/THIMSY/missing.update.tar",
            "error:no file",
        ),
        ("9:update:/etc/passwd", "error:not an update file"),
        ("10:update", "error:"), // no package key
    ] {
        rig.set(STATE_KEY, "queued");
        assert!(rig.ask(request).starts_with(answer), "{request}");
        assert_eq!(rig.state(), "failed:nofile", "{request}");
    }
    assert!(rig.spawned().is_empty());
}

#[test]
fn a_child_that_dies_without_its_state_leaves_failed() {
    let rig = UpdateRig::started();
    assert_eq!(rig.apply(11), "ok");
    rig.set(STATE_KEY, "writing");
    assert!(rig.finish(0, 139));
    assert_eq!(rig.state(), "failed:crashed");
    // A refusal thimsy-update wrote itself is kept.
    assert_eq!(rig.apply(12), "ok");
    rig.set(STATE_KEY, "failed:device");
    assert!(rig.finish(1, 1));
    assert_eq!(rig.state(), "failed:device");
}

/// The games drive is mounted at about the menu's first frame: a settle that comes too early for it runs again.
#[test]
fn files_left_are_cleared_once_the_games_drive_is_there() {
    let rig = UpdateRig::started();
    rig.drives_change();
    assert!(rig.spawned().is_empty()); // the menu first
    rig.set_key(MENU_SHOWN_KEY, "1");
    assert!(rig.finish(0, FILES_LEFT));
    assert_eq!(rig.spawned().len(), 1);
    rig.drives_change(); // another drive
    assert_eq!(rig.spawned().len(), 2);
    rig.drives_change(); // the games drive, while that one looks
    assert_eq!(rig.spawned().len(), 2);
    assert!(rig.finish(1, FILES_LEFT));
    assert_eq!(rig.spawned().len(), 3);
    assert!(rig.finish(2, 0));
    rig.drives_change();
    assert_eq!(rig.steps(), ["settle"; 3]);
}

#[test]
fn a_start_with_no_update_behind_it_settles_once_whatever_the_drives_do() {
    let rig = UpdateRig::started();
    rig.set_key(MENU_SHOWN_KEY, "1");
    rig.drives_change();
    assert!(rig.finish(0, 0));
    rig.drives_change();
    rig.drives_change();
    assert_eq!(rig.steps(), ["settle"]);
}

/// An apply clears what an earlier update left by itself, and its own files must stay.
#[test]
fn files_left_wait_while_an_update_is_written() {
    let rig = UpdateRig::started();
    rig.set_key(MENU_SHOWN_KEY, "1");
    assert!(rig.finish(0, FILES_LEFT));
    assert_eq!(rig.apply(31), "ok");
    rig.drives_change();
    assert_eq!(rig.steps(), ["settle", "apply"]);
}

#[test]
fn the_menu_shown_settles_on_a_plain_boot_once_per_session() {
    let rig = UpdateRig::started();
    assert!(rig.spawned().is_empty());
    rig.set_key(MENU_SHOWN_KEY, "1");
    assert_eq!(rig.steps(), ["settle"]);
    // The key raised once more changes nothing.
    rig.set_key(MENU_SHOWN_KEY, "0");
    rig.set_key(MENU_SHOWN_KEY, "1");
    assert_eq!(rig.spawned().len(), 1);
    // While it settles, an apply is refused as busy.
    rig.set(STATE_KEY, "queued");
    assert!(rig.apply(13).starts_with("error:"));
    assert_eq!(rig.state(), "failed:busy");
    assert!(rig.finish(0, 0));
    assert_eq!(*rig.requests.borrow(), ["programs:look"]); // another version's may have gone
    assert_eq!(rig.apply(14), "ok");
}

const NOTHING: [&str; 0] = [];

/// BOOT-1S 1.8: drivers and services start after the menu, so the menu alone keeps nothing.
#[test]
fn a_trial_is_kept_ten_seconds_after_the_late_drivers_and_services() {
    let rig = UpdateRig::trial();
    rig.mark("late-modules");
    rig.show_menu();
    rig.steps_of_time(20000);
    assert_eq!(rig.steps(), NOTHING);
    rig.mark(DEFERRED_DONE); // the services: a driver still loads
    rig.steps_of_time(20000);
    assert_eq!(rig.steps(), NOTHING);
    rig.mark("late-modules-done");
    rig.steps_of_time(MARKS_POLL); // seen at the next look at the latest
    rig.steps_of_time(QUIET - 1000);
    assert_eq!(rig.steps(), NOTHING);
    rig.steps_of_time(1000);
    assert_eq!(rig.steps(), ["commit"]);
    rig.steps_of_time(60000);
    assert_eq!(rig.steps(), ["commit"]); // once
}

#[test]
fn with_no_late_drivers_the_services_are_enough() {
    let rig = UpdateRig::trial();
    rig.show_menu();
    rig.mark(DEFERRED_DONE);
    rig.steps_of_time(MARKS_POLL + QUIET);
    assert_eq!(rig.steps(), ["commit"]);
}

/// The session's key is also set when rcD could not start or did not end: it keeps no trial.
#[test]
fn services_that_never_finish_keep_no_trial() {
    let rig = UpdateRig::trial();
    rig.show_menu();
    rig.set_key(DEFERRED_DONE_KEY, "1");
    rig.steps_of_time(400_000);
    assert_eq!(rig.steps(), NOTHING);
    let logs = rig.logs.borrow().clone();
    let said = logs.iter().filter(|line| line.contains("it is not kept"));
    assert_eq!(said.count(), 1);
    assert_eq!(rig.host.before_shutdown(), 0);
    assert_eq!(rig.steps(), NOTHING);
}

/// A user who switches off soon after the start: nothing before the services have finished, the commit (which the
/// shutdown waits for) after them.
#[test]
fn a_switch_off_keeps_a_trial_only_after_the_services() {
    let rig = UpdateRig::trial();
    rig.show_menu();
    assert_eq!(rig.host.before_shutdown(), 0);
    assert!(!rig.host.holds_shutdown());
    assert_eq!(rig.steps(), NOTHING);
    rig.mark(DEFERRED_DONE);
    assert_eq!(rig.host.before_shutdown(), COMMIT_WAIT);
    assert_eq!(rig.steps(), ["commit"]);
    assert!(rig.host.holds_shutdown());
    assert!(rig.finish(0, 0));
    assert!(!rig.host.holds_shutdown());
    rig.steps_of_time(60000);
    assert_eq!(rig.steps(), ["commit"]);
}

#[test]
fn a_switch_off_during_the_ten_seconds_commits_once() {
    let rig = UpdateRig::trial();
    rig.mark(DEFERRED_DONE);
    rig.show_menu();
    rig.steps_of_time(3000);
    assert_eq!(rig.steps(), NOTHING);
    assert_eq!(rig.host.before_shutdown(), COMMIT_WAIT);
    rig.steps_of_time(QUIET);
    assert_eq!(rig.steps(), ["commit"]);
}

/// The commit comes while the system is in use: a sleep asked for just then waits for it as a doze.
#[test]
fn a_sleep_waits_for_the_commit() {
    let rig = UpdateRig::trial();
    rig.mark(DEFERRED_DONE);
    rig.show_menu();
    rig.steps_of_time(QUIET - 1000);
    assert_eq!(rig.doze(), None);
    let before = rig.doze_changes.get();
    rig.steps_of_time(1000);
    assert_eq!(rig.steps(), ["commit"]);
    let why = "Update: a system update is being settled";
    assert_eq!(rig.doze().as_deref(), Some(why));
    assert!(rig.finish(0, 0));
    assert_eq!(rig.doze(), None);
    assert_eq!(rig.doze_changes.get(), before + 2); // the session looks again: the doze ends in the suspend
}

/// A switch-off without the menu, on a trial whose services ran all the same (rcD's fallback).
#[test]
fn a_switch_off_without_the_menu_keeps_no_trial() {
    let rig = UpdateRig::trial();
    rig.mark(DEFERRED_DONE);
    rig.start();
    assert_eq!(rig.host.before_shutdown(), 0);
    assert_eq!(rig.steps(), NOTHING);
}

/// A shutdown lets a settle that runs finish as well, and waits for nothing on a plain boot after it.
#[test]
fn a_shutdown_waits_for_the_step_that_runs() {
    let rig = UpdateRig::started();
    rig.set_key(MENU_SHOWN_KEY, "1");
    assert_eq!(rig.host.before_shutdown(), COMMIT_WAIT);
    assert!(rig.finish(0, 0));
    assert_eq!(rig.host.before_shutdown(), 0);
    assert_eq!(rig.steps(), ["settle"]);
}

/// The session crashed and init started it again: the marks say where the boot stands, and the ten seconds are counted
/// afresh.
#[test]
fn a_session_started_again_on_a_trial_counts_again() {
    let rig = UpdateRig::trial();
    rig.set(MENU_SHOWN_KEY, "1");
    rig.mark(DEFERRED_DONE);
    rig.start();
    rig.host.tick();
    rig.steps_of_time(QUIET - 500);
    assert_eq!(rig.steps(), NOTHING);
    rig.steps_of_time(1000);
    assert_eq!(rig.steps(), ["commit"]);
}

/// Nano's splash (first_frame) came, the menu never did: the trial stays one, and the card goes back.
#[test]
fn nano_lighting_the_screen_keeps_no_trial() {
    let rig = UpdateRig::trial();
    rig.start();
    rig.set_key("sys.thimsy.nano.first_frame", "1");
    assert!(rig.spawned().is_empty());
}

#[test]
fn a_session_started_after_the_menu_showed_still_settles() {
    let rig = UpdateRig::new();
    rig.set(MENU_SHOWN_KEY, "1");
    rig.start();
    assert_eq!(rig.steps(), ["settle"]);
}

// ---- A menu that crashes on a trial boot ----------------------------------------------------------------------------

#[test]
fn a_crash_of_the_menu_starts_the_wait_again() {
    let rig = UpdateRig::trial();
    rig.mark(DEFERRED_DONE);
    rig.show_menu();
    rig.steps_of_time(QUIET - 1000);
    rig.crashed(1);
    rig.steps_of_time(QUIET);
    assert_eq!(rig.steps(), NOTHING);
    assert_eq!(rig.host.before_shutdown(), 0); // no switch-off keeps it before the wait is over
    assert_eq!(rig.steps(), NOTHING);
    rig.steps_of_time(MARKS_POLL);
    assert_eq!(rig.steps(), ["commit"]);
    rig.crashed(2);
    rig.crashed(3); // the new system is the card's by now
    assert!(rig.requests.borrow().is_empty());
}

#[test]
fn the_third_crash_restarts_the_device_with_the_menu_or_without() {
    for menu in [true, false] {
        let rig = UpdateRig::trial();
        rig.start();
        if menu {
            rig.set_key(MENU_SHOWN_KEY, "1");
        }
        rig.host.tick();
        rig.crashed(1);
        rig.crashed(2);
        assert!(rig.requests.borrow().is_empty());
        rig.crashed(3);
        assert_eq!(*rig.requests.borrow(), ["reboot"]);
        rig.crashed(4); // the shutdown is on its way
        assert_eq!(rig.requests.borrow().len(), 1);
        assert_eq!(rig.host.before_shutdown(), 0);
        assert_eq!(rig.steps(), NOTHING);
        rig.host.stop();
    }
}

#[test]
fn crashes_on_a_plain_boot_change_nothing() {
    let rig = UpdateRig::started();
    rig.set_key(MENU_SHOWN_KEY, "1");
    (1..6).for_each(|count| rig.crashed(count));
    assert!(rig.requests.borrow().is_empty());
    assert_eq!(rig.steps(), ["settle"]);
}

// ---- "Install without a way back?" ----------------------------------------------------------------------------------

#[test]
fn without_a_way_back_only_for_the_one_it_was_answered_for() {
    let rig = UpdateRig::started();
    rig.set(NO_BACKUP_KEY, "1");
    assert_eq!(rig.apply(21), "ok");
    let argv = |n: usize| rig.spawned()[n].argv.iter().map(text).collect::<Vec<_>>();
    assert_eq!(rig.spawned().len(), 1);
    let file = text(rig.root().at(FILE));
    let tool = "/tools//usr/libexec/thimsy/thimsy-update";
    assert_eq!(argv(0), [tool, "apply", "--without-backup", &file]);
    assert_eq!(rig.value(NO_BACKUP_KEY), "");
    assert!(rig.finish(0, 1));
    assert_eq!(rig.apply(22), "ok");
    assert_eq!(rig.spawned().len(), 2);
    assert_eq!(argv(1).len(), 3);
}
