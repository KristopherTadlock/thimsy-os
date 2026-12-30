// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The drivers that load after the menu (linux/docs/init.md "Modules"): S03modules leaves a mark when it leaves some to
//! D12drivers, which leaves another when it is through with them, whatever failed. Until then a device they bring may
//! still be missing.

use thimsy_base::boot_marks;

use crate::io::sysfs::Sysfs;

pub const LATE_DRIVERS_MARK: &str = "late-modules";
pub const LATE_DRIVERS_DONE_MARK: &str = "late-modules-done";

pub fn late_drivers_pending(sysfs: &Sysfs) -> bool {
    let there = |mark: &str| sysfs.exists(format!("{}/{mark}", boot_marks::DIR));
    there(LATE_DRIVERS_MARK) && !there(LATE_DRIVERS_DONE_MARK)
}
