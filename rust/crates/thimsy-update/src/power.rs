// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Is there enough power to change the system? /sys/class/power_supply as the kernel has it, any driver: a battery by its
//! type (one of a controller or a pen, scope Device, is not the handheld's), a charger by "online" of anything that is no
//! battery.

use std::os::unix::ffi::OsStrExt;

use thimsy_base::{number, path};

use crate::text::{first_line, read_small};

#[derive(Default)]
pub struct Power {
    /// The battery's; none when there is none or it does not say.
    percent: Option<i32>,
    charger: bool,
}

impl Power {
    /// `root`: a prefix for /sys, empty on a unit.
    pub fn read(root: &[u8]) -> Self {
        let mut power = Self::default();
        let folder = [root, b"/sys/class/power_supply"].concat();
        let supplies = std::fs::read_dir(path(&folder)).into_iter().flatten();
        for supply in supplies.flatten() {
            let name = supply.file_name();
            if name.as_bytes().starts_with(b".") {
                continue;
            }
            let line = |what: &str| {
                let file = [&folder, &b"/"[..], name.as_bytes(), b"/", what.as_bytes()].concat();
                first_line(&read_small(&file)).to_vec()
            };
            let kind = line("type");
            if kind == b"Battery" {
                if line("scope") == b"Device" {
                    continue;
                }
                let capacity = line("capacity");
                if !capacity.is_empty() {
                    power.percent = Some(number::int(&capacity));
                }
                power.charger |= matches!(&line("status")[..], b"Charging" | b"Full");
            } else if !kind.is_empty() && line("online") == b"1" {
                power.charger = true;
            }
        }
        power
    }

    /// Too little for what is to come: a battery under `floor` percent and no charger. A device that says nothing of its
    /// battery is not held up.
    pub fn too_low(&self, floor: i32) -> bool {
        self.percent.is_some_and(|p| (0..floor).contains(&p)) && !self.charger
    }
}
