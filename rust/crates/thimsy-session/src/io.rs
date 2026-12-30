// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the session reads and writes of the kernel's, and the programs it starts. Every call into C that this program
//! alone makes is in [`sys`]; the rest has no unsafe code but the two forks in [`proc`].

pub mod blkid;
pub mod cgroup;
pub mod deep_sleep_guard;
pub mod drive_covers;
pub mod evdev;
pub mod idmap;
pub mod launch_views;
pub mod loop_device;
pub mod mounter;
pub mod netlink;
pub mod ports_image;
pub mod power_off;
pub mod privileges;
#[allow(unsafe_code)]
pub mod proc;
pub mod program_files;
pub mod program_mounts;
pub mod run_paths;
pub mod share;
pub mod sleep_log;
pub mod syncthing;
#[allow(unsafe_code)]
pub mod sys;
pub mod sysfs;
pub mod usb;
pub mod watch;

#[cfg(test)]
mod tests;
