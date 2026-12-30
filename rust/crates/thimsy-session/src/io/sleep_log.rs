// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Where a sleep stopped (development images only). A device that does not wake is switched off by its power key, and
//! the session's log, in RAM, is gone. So three lines go to the card as they happen, in /storage/.bootlog/sleep.txt:
//! just before the write that suspends, straight after it returns, and once the screen's light is back. S00devlog keeps
//! the file with the next start's logs and says when its last line is not the screen's. The folder is S00devlog's
//! (root's, 0700); without it, as on a release image, nothing is written.
//!
//! Each line is written and fsynced by a child the session waits for only so long: after a bad resume the card may not
//! answer, and the line must not keep the screen dark. The resume's line is not waited for at all before the backlight
//! is back; the screen's line waits for it, so they stay in order.
//!
//! Each line goes to the kernel's log as well (/dev/kmsg), which pstore keeps in RAM through a warm restart: a record
//! that does not need the card.

use std::fs::{self, File, OpenOptions};
use std::io::Write;
use std::os::unix::fs::{MetadataExt, OpenOptionsExt};

use thimsy_base::sys::{self as base, O_DIRECTORY, O_NOFOLLOW};

use super::proc;
use super::sysfs::{Sysfs, text};

pub const SLEEP_LOG_DIR: &str = "/storage/.bootlog";
pub const SLEEP_LOG_NAME: &str = "sleep.txt";

/// Before the suspend the line has to be on the card; after it the screen comes first.
const BEFORE_WAIT_MS: i64 = 3000;
const AFTER_WAIT_MS: i64 = 500;

fn line(sysfs: &Sysfs, path: impl AsRef<[u8]>) -> Vec<u8> {
    sysfs.read_line(path).unwrap_or_default()
}

/// What woke the device, for the log: "irq 35 (rk817)" from /sys/power/pm_wakeup_irq, which needs
/// CONFIG_PM_SLEEP_DEBUG. None when the kernel does not say.
pub fn wake_reason(sysfs: &Sysfs) -> Option<Vec<u8>> {
    let irq = sysfs.read_int("/sys/power/pm_wakeup_irq")?;
    if irq <= 0 {
        return None;
    }
    let mut reason = format!("irq {irq}").into_bytes();
    let actions = line(sysfs, format!("/sys/kernel/irq/{irq}/actions"));
    if !actions.is_empty() {
        reason.extend(text([b" (", &actions, b")"]));
    }
    Some(reason)
}

/// The device and the step a refused suspend stopped at (/sys/power/suspend_stats), None when unknown.
pub fn suspend_failure(sysfs: &Sysfs) -> Option<Vec<u8>> {
    let device = line(sysfs, "/sys/power/suspend_stats/last_failed_dev");
    let step = line(sysfs, "/sys/power/suspend_stats/last_failed_step");
    let known = !device.is_empty() || !step.is_empty();
    known.then(|| text([b"stopped at device '", &device, b"', step '", &step, b"'"]))
}

/// A sleep whose last line is not written yet.
#[derive(Debug, Default)]
struct Sleep {
    /// CLOCK_BOOTTIME, which counts the time asleep
    began: f64,
    /// The child that may still write the resume's line
    resumed: Option<i32>,
}

#[derive(Debug, Default)]
pub struct SleepLog {
    sysfs: Sysfs,
    on: bool,
    sleep: Option<Sleep>,
}

impl SleepLog {
    /// With `on` false nothing is ever written (a release image).
    pub fn new(sysfs: Sysfs, on: bool) -> Self {
        Self {
            sysfs,
            on,
            sleep: None,
        }
    }

    /// `state`: the word about to be written to /sys/power/state.
    pub fn before_suspend(&mut self, state: &str) {
        if !self.on {
            return;
        }
        let mode = match line(&self.sysfs, "/sys/power/mem_sleep") {
            mode if mode.is_empty() => b"unknown".to_vec(),
            mode => mode,
        };
        let said = text([b"suspend: ", state.as_bytes(), b", mem_sleep ", &mode]);
        wait_for(self.mark(&said), BEFORE_WAIT_MS);
        self.sleep = Some(Sleep {
            began: base::seconds_up(), // after the line, whose fsync is no sleep
            resumed: None,
        });
    }

    /// `result`: that write's error, or that it slept.
    pub fn resumed(&mut self, result: Result<(), &str>) {
        let Some(sleep) = &self.sleep else { return };
        let mut said =
            format!("resumed after {:.1} s: ", base::seconds_up() - sleep.began).into_bytes();
        match result {
            Err(why) => {
                said.extend(text([b"it did not sleep, ", why.as_bytes()]));
                if let Some(place) = suspend_failure(&self.sysfs) {
                    said.extend(text([b", ", &place]));
                }
            }
            Ok(()) => said.extend(match wake_reason(&self.sysfs) {
                Some(why) => text([b"woken by ", &why]),
                None => b"the kernel does not say what woke it".to_vec(),
            }),
        }
        let child = self.mark(&said); // not waited for: the backlight is next
        if let Some(sleep) = &mut self.sleep {
            sleep.resumed = child;
        }
    }

    /// The end of a sleep that [`Self::before_suspend`] began: the backlights as they read now, or why the screen stays
    /// dark. Nothing outside such a sleep (a doze's wake), nor a second time.
    pub fn screen(&mut self, kept_dark: Option<&str>) {
        let Some(sleep) = self.sleep.take() else {
            return;
        };
        let mut said = b"screen:".to_vec();
        match kept_dark {
            Some(why) => said.extend(text([b" ", why.as_bytes()])),
            None => {
                for backlight in self.sysfs.backlights() {
                    let name = backlight.rsplit(|c| *c == b'/').next().unwrap_or_default();
                    let level = match line(&self.sysfs, text([&backlight, b"/brightness"])) {
                        level if level.is_empty() => b"?".to_vec(),
                        level => level,
                    };
                    said.extend(text([b" ", name, b" at ", &level]));
                }
            }
        }
        wait_for(sleep.resumed, AFTER_WAIT_MS);
        wait_for(self.mark(&said), AFTER_WAIT_MS);
    }

    /// The child that writes the line, when there is one.
    fn mark(&self, said: &[u8]) -> Option<i32> {
        let kmsg = OpenOptions::new()
            .append(true)
            .open(thimsy_base::path(&self.sysfs.path("/dev/kmsg")));
        if let Ok(mut kmsg) = kmsg {
            let _ = kmsg.write(&text([b"thimsy-session: sleep: ", said, b"\n"]));
        }
        let dir = self.sysfs.path(SLEEP_LOG_DIR);
        let about = fs::symlink_metadata(thimsy_base::path(&dir)).ok()?;
        if !about.is_dir() || about.uid() != base::effective_ids().0 {
            return None;
        }
        // The clock of session.log and of the kernel's log.
        let now = base::monotonic_ms();
        let time = format!("{}.{:03} ", now / 1000, now % 1000);
        let line = text([time.as_bytes(), said, b"\n"]);
        proc::in_child(|| write_line(&dir, &line)).ok()
    }
}

/// In the child, which a dead card may hold for ever.
fn write_line(dir: &[u8], line: &[u8]) -> bool {
    let path = text([dir, b"/", SLEEP_LOG_NAME.as_bytes()]);
    let file = OpenOptions::new()
        .append(true)
        .create(true)
        .mode(0o600)
        .custom_flags(O_NOFOLLOW)
        .open(thimsy_base::path(&path));
    let done = file.and_then(|mut file| {
        file.write_all(line)?;
        file.sync_all()
    });
    // The new name too.
    let dir = File::options()
        .read(true)
        .custom_flags(O_DIRECTORY)
        .open(thimsy_base::path(dir));
    let _ = dir.and_then(|dir| dir.sync_all());
    done.is_ok()
}

/// One that takes longer is the session's reap's.
fn wait_for(child: Option<i32>, most_ms: i64) {
    if let Some(pid) = child {
        proc::wait_child(pid, most_ms);
    }
}
