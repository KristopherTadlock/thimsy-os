// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Where a sleep stopped: what each line says, that a line is on the card before the suspend goes on, and that a
//! release image writes none.

use std::os::unix::fs::{OpenOptionsExt, symlink};
use std::time::Instant;

use thimsy_base::sys::O_NONBLOCK;

use crate::io::sleep_log::SleepLog;
use crate::io::sys::make_fifo;
use crate::io::sysfs::Sysfs;
use crate::testing::{TempDir, text};

const FILE: &str = "/storage/.bootlog/sleep.txt";

fn set_up(dev: bool) -> (TempDir, SleepLog) {
    let t = TempDir::new();
    t.write("/sys/power/mem_sleep", "[s2idle] deep\n");
    t.write("/sys/class/backlight/backlight/brightness", "128\n");
    t.write("/storage/.bootlog/last", "1\n");
    let log = SleepLog::new(Sysfs::new(t.path()), dev);
    (t, log)
}

/// The lines without their times.
fn lines(t: &TempDir) -> Vec<String> {
    let line = |line: &str| line.split_once(' ').map_or("", |(_, said)| said).into();
    text(t.read(FILE)).lines().map(line).collect()
}

fn exists(t: &TempDir, name: &str) -> bool {
    thimsy_base::path(&t.at(name)).exists()
}

#[test]
fn three_lines_for_a_sleep_that_came_back() {
    let (t, mut log) = set_up(true);
    log.before_suspend("mem");
    // Before it sleeps
    assert_eq!(lines(&t), ["suspend: mem, mem_sleep [s2idle] deep"]);
    t.write("/sys/power/pm_wakeup_irq", "35\n");
    t.write("/sys/kernel/irq/35/actions", "rk817\n");
    log.resumed(Ok(()));
    log.screen(None);
    let said = lines(&t);
    assert_eq!(said.len(), 3); // the screen's line is written after the resume's
    // The time is not checked: on a busy machine it is not 0.0.
    assert!(said[1].starts_with("resumed after "), "{}", said[1]);
    assert!(said[1].contains(" s: woken by irq 35 (rk817)"));
    assert_eq!(said[2], "screen: backlight at 128");
    log.screen(None); // a doze's wake, or the end of the same one: no sleep is open
    assert_eq!(lines(&t).len(), 3);
}

#[test]
fn a_suspend_the_kernel_refused_names_the_driver() {
    let (t, mut log) = set_up(true);
    t.write("/sys/power/suspend_stats/last_failed_dev", "mmc1:aaaa\n");
    t.write("/sys/power/suspend_stats/last_failed_step", "suspend\n");
    log.before_suspend("mem");
    log.resumed(Err("write: Device or resource busy"));
    log.screen(None);
    let said = lines(&t);
    assert_eq!(said.len(), 3);
    let why = "it did not sleep, write: Device or resource busy, stopped at device 'mmc1:aaaa', step 'suspend'";
    assert!(said[1].contains(why), "{}", said[1]);
}

#[test]
fn a_wake_nobody_explains_and_a_screen_kept_dark() {
    let (t, mut log) = set_up(true);
    log.before_suspend("freeze");
    log.resumed(Ok(()));
    log.screen(Some("kept dark"));
    let said = lines(&t);
    assert_eq!(said.len(), 3);
    assert!(said[1].contains("the kernel does not say what woke it"));
    assert_eq!(said[2], "screen: kept dark");
}

#[test]
fn a_release_image_or_no_log_folder_writes_nothing() {
    let (t, mut log) = set_up(false);
    log.before_suspend("mem");
    log.resumed(Ok(()));
    log.screen(None);
    assert!(!exists(&t, FILE));
    let bare = TempDir::new();
    let mut other = SleepLog::new(Sysfs::new(bare.path()), true);
    other.before_suspend("mem");
    assert!(!exists(&bare, "/storage/.bootlog"));
}

/// The kernel's log has the lines too: pstore keeps it when the card is what did not come back.
#[test]
fn the_kernels_log_has_each_line_at_once() {
    let (t, mut log) = set_up(true);
    t.write("/dev/kmsg", "");
    let kmsg = || text(t.read("/dev/kmsg"));
    log.before_suspend("mem");
    let first = "thimsy-session: sleep: suspend: mem, mem_sleep [s2idle] deep\n";
    assert_eq!(kmsg(), first);
    log.resumed(Ok(()));
    assert!(kmsg().contains("\nthimsy-session: sleep: resumed after "));
    log.screen(None);
    assert!(kmsg().contains("\nthimsy-session: sleep: screen: backlight at 128\n"));
}

/// The card does not answer after the resume (here: opening the file never ends). The backlight waits for none of it.
#[test]
fn a_dead_card_does_not_hold_the_backlight() {
    let (t, mut log) = set_up(true);
    log.before_suspend("mem");
    let file = t.at(FILE);
    std::fs::remove_file(thimsy_base::path(&file)).expect("the log");
    make_fifo(&file, 0o600).expect("a FIFO");
    let start = Instant::now();
    log.resumed(Ok(()));
    assert!(start.elapsed().as_millis() < 400);
    // Lets the child go.
    let _reader = std::fs::OpenOptions::new()
        .read(true)
        .custom_flags(O_NONBLOCK)
        .open(thimsy_base::path(&file))
        .expect("the FIFO");
    log.screen(None);
}

#[test]
fn the_line_is_never_written_through_a_link() {
    let (t, mut log) = set_up(true);
    t.write("/victim", "root's\n");
    symlink(
        thimsy_base::path(&t.at("/victim")),
        thimsy_base::path(&t.at(FILE)),
    )
    .expect("a link");
    log.before_suspend("mem");
    assert_eq!(text(t.read("/victim")), "root's\n");
}
