// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The backlight's power and the suspend between refreshes, through sysfs under root.
//!
//!   backlight  bl_power of every /sys/class/backlight entry: 0 (on) with the screen, 4 (FB_BLANK_POWERDOWN) without
//!              it. The brightness level is left alone, so Nano starts at the level it keeps. Always 0 again before the
//!              program exits for the boot.
//!   suspend    (--suspend only) the RTC alarm at the next read (/sys/class/rtc/rtc0/wakealarm, cleared first), then
//!              "mem" to /sys/power/state, which returns after the wake: the alarm, the power key, or the charger's own
//!              interrupt if it is a wakeup source. Guesses for the ARCs, checked in Phase 0 before the session turns
//!              it on (modules/Charge.h, kChargeSuspend): rtc0 is the RK817's and wakes the SoC from mem, and the RK817
//!              keeps charging in suspend.

use std::fs::OpenOptions;
use std::io::{self, Write};
use std::os::unix::ffi::OsStrExt;

use thimsy_base::{path as as_path, show, sys};

/// The value in one write, as sysfs takes it, to a file that is there.
fn write_file(path: &[u8], value: &str) -> io::Result<()> {
    let mut file = OpenOptions::new().write(true).open(as_path(path))?;
    if file.write(value.as_bytes())? == value.len() {
        Ok(())
    } else {
        Err(io::Error::from_raw_os_error(sys::EIO))
    }
}

pub fn set_backlight_power(root: &[u8], on: bool) {
    let dir = [root, b"/sys/class/backlight"].concat();
    for entry in std::fs::read_dir(as_path(&dir))
        .into_iter()
        .flatten()
        .flatten()
    {
        let name = entry.file_name();
        if !name.as_bytes().starts_with(b".") {
            let power = [&dir, &b"/"[..], name.as_bytes(), b"/bl_power"].concat();
            let _ = write_file(&power, if on { "0" } else { "4" });
        }
    }
}

/// An error when the alarm or the suspend could not be written.
pub fn suspend_for(root: &[u8], seconds: i64) -> Result<(), String> {
    let write = |path: &[u8], value: &str| {
        let path = [root, path].concat();
        write_file(&path, value).map_err(|e| format!("{}: {}", show(&path), crate::why(&e)))
    };
    let alarm = b"/sys/class/rtc/rtc0/wakealarm";
    write(alarm, "0")?;
    write(alarm, &format!("+{}", seconds.max(1)))?;
    write(b"/sys/power/state", "mem")
}
