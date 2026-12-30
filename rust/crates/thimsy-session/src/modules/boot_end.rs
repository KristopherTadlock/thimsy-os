// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! BootEnd: the end of the start (BOOT-1500; linux/docs/init.md "A faster start"; DECISIONS.md CU-BOOT-1500-1). When
//! the menu's first frame is on the screen (sys.thimsy.nano.menu_shown=1) the module says in the log how often Nano had
//! to wait for the card until then: its major page faults, from /proc/<pid>/stat. The read-ahead is there to bring that
//! number near zero, and linux/tools/boot_times.py prints it, so its effect is read from one start.
//!
//! It also ends the start's quick RCU: S00base sets /sys/kernel/rcu_expedited to 1, which makes the kernel finish at
//! once what it otherwise waits 10 to 30 ms for (each input device opened and grabbed, each driver loaded and mount
//! made), at the price of interrupting every core. The menu and the games are not to pay that, so it is 0 again from
//! the menu's first frame, or [`GIVE_UP`] after the session's start when no menu comes (the charge screen, a Nano that
//! cannot start). Not when Nano starts again: only a boot is hurried.
//!
//! Nothing runs per frame: the module acts once a boot, on one key or its timer.

use thimsy_base::number;

use super::perf::MENU_SHOWN_KEY;
use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module};
use crate::io::sysfs::text;

pub fn make() -> Box<dyn Module> {
    Box::new(BootEnd { over: false })
}

pub const RCU_EXPEDITED: &str = "/sys/kernel/rcu_expedited";
pub const GIVE_UP: Ms = 30_000;
const NANO_PID: &str = "/run/thimsy/nano.pid";

/// The major page faults (the pages read from the card) in a /proc/<pid>/stat line; None when the line is not one.
pub fn major_faults(stat: &[u8]) -> Option<i64> {
    // The program's name is between brackets and may hold spaces and brackets of its own.
    let name = stat.iter().rposition(|c| *c == b')')?;
    let line = stat[name + 1..].split(|c| *c == b'\n').next()?;
    // After the name: state ppid pgrp session tty_nr tpgid flags minflt cminflt majflt ...
    let mut words = line.split(|c| *c == b' ').filter(|word| !word.is_empty());
    number::long(words.nth(9)?).filter(|faults| *faults >= 0)
}

const TIMER_GIVE_UP: i32 = 1;

struct BootEnd {
    /// The menu has shown.
    over: bool,
}

fn end_quick_rcu(ctx: &Context) {
    let now = ctx.sysfs().read_line(RCU_EXPEDITED);
    if now.is_some_and(|now| now != b"0")
        && let Err(why) = ctx.sysfs().write(RCU_EXPEDITED, "0")
    {
        ctx.log(format!("the quick RCU stays on: {why}"));
    }
}

fn nanos_faults(ctx: &Context) -> Option<i64> {
    let pid = ctx.sysfs().read_line(NANO_PID).filter(|p| !p.is_empty())?;
    major_faults(&ctx.sysfs().read_line(text([b"/proc/", &pid, b"/stat"]))?)
}

impl Module for BootEnd {
    fn name(&self) -> &'static str {
        "BootEnd"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.watch(MENU_SHOWN_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        // A session started again later on?
        self.over = ctx.is_on(MENU_SHOWN_KEY);
        if self.over {
            end_quick_rcu(ctx);
        } else {
            ctx.set_timer_in(TIMER_GIVE_UP, GIVE_UP);
        }
        true
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        end_quick_rcu(ctx);
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, value: &[u8]) {
        if self.over || value != b"1" {
            return;
        }
        self.over = true;
        ctx.cancel_timer(TIMER_GIVE_UP);
        end_quick_rcu(ctx);
        ctx.log(match nanos_faults(ctx) {
            None => "the menu is on the screen".into(),
            Some(faults) => {
                format!("the menu is on the screen; Nano waited for the card {faults} times")
            }
        });
    }
}
