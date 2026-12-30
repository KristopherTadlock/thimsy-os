// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-start: /init of the start system (linux/docs/update.md, "The start system"), the small EROFS in the card's boot
//! entry that U-Boot starts when the record says so. It is the only program there: static, process 1, no shell and no
//! module. It finds the card this start is about, mounts the games drive to read it, does the update's next step
//! (thimsy_update::starter), shows how far it is and restarts.
//!
//! It reads /start.conf (tools/card_image.py start: device, layout, rotation), /pictures/<w>x<h>.pack (nano-bootpack
//! --start) and of the kernel command line only thimsy.start=<the record's nonce>. The buttons do nothing; the text says
//! not to switch off. Its log goes to the kernel's.
//!
//! The kernel mounts /dev before it starts this (DEVTMPFS_MOUNT). Where a standard descriptor is not open, Rust's runtime
//! opens /dev/null for it, so no file that is opened here, the card's above all, can have standard error's number.

#![deny(unsafe_code)]
// The C library's own warning about names of people and machines, which nothing here looks up.
#![allow(linker_messages)]

#[allow(unsafe_code)]
mod kernel;
mod locale;
mod picture;
mod screen;

use std::cell::RefCell;
use std::fs::{File, OpenOptions};
use std::io::Write;
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::thread::sleep;
use std::time::{Duration, Instant};

use kernel::{
    Leave, MS_NOATIME, MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_NOSYMFOLLOW, MS_RDONLY, mount_at,
};
use screen::Screen;
use thimsy_base::{number, show, sys};
use thimsy_update::power::Power;
use thimsy_update::starter::{End, Options, Say, cards_of, start_system};
use thimsy_update::text::{first_line, read_small, value_of, word_of};

/// Percent, without a charger.
const BATTERY_FLOOR: i32 = 15;
const CARD_WAIT: Duration = Duration::from_secs(5);
/// A text nobody answers: the battery is not emptied.
const GIVE_UP: Duration = Duration::from_secs(5 * 60);
/// No progress for this long: the watchdog may restart.
const STUCK: Duration = Duration::from_secs(3 * 60);

/// One line in the kernel's log.
fn log(line: &str) {
    if let Ok(mut log) = OpenOptions::new().write(true).open("/dev/kmsg") {
        let _ = log.write_all(format!("<5>thimsy-start: {line}\n").as_bytes());
    }
}

/// The names in a folder of the kernel's or of this system's, in order.
fn names_in(folder: &str) -> Vec<String> {
    let entries = std::fs::read_dir(folder).into_iter().flatten().flatten();
    let names = entries.filter_map(|entry| entry.file_name().into_string().ok());
    let mut names: Vec<_> = names.filter(|name| !name.starts_with('.')).collect();
    names.sort_unstable();
    names
}

/// The watchdog, fed as long as the work moves on, and closed as it wants before a restart.
#[derive(Clone)]
struct Watchdog(Arc<Mutex<(Option<File>, Instant)>>);

impl Watchdog {
    fn start() -> Self {
        let node = OpenOptions::new().write(true).open("/dev/watchdog").ok();
        let dog = Self(Arc::new(Mutex::new((node, Instant::now()))));
        let fed = dog.clone();
        let feed = move || {
            while fed.feed() {
                sleep(Duration::from_secs(1));
            }
        };
        let _ = std::thread::Builder::new().spawn(feed);
        dog
    }

    fn lock(&self) -> MutexGuard<'_, (Option<File>, Instant)> {
        self.0.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// False when there is none, or no more.
    fn feed(&self) -> bool {
        let (node, moved_on) = &mut *self.lock();
        let Some(node) = node else { return false };
        moved_on.elapsed() >= STUCK || node.write_all(b"1").is_ok()
    }

    fn moved_on(&self) {
        self.lock().1 = Instant::now();
    }

    fn end(&self) {
        if let Some(mut node) = self.lock().0.take() {
            let _ = node.write_all(b"V");
        }
    }

    fn leave(&self, how: Leave) -> ! {
        kernel::unmount(c"/games");
        self.end();
        kernel::leave(how);
        loop {
            sleep(GIVE_UP);
        }
    }
}

/// The whole disks the kernel has, but none that cannot be a card.
fn disks() -> Vec<Vec<u8>> {
    let other = |name: &String| {
        let kinds = ["loop", "ram", "zram", "mtd"];
        kinds.iter().any(|kind| name.starts_with(kind))
            || name.contains("boot")
            || name.contains("rpmb")
    };
    let names = names_in("/sys/block")
        .into_iter()
        .filter(|name| !other(name));
    names
        .map(|name| format!("/dev/{name}").into_bytes())
        .collect()
}

/// The node of a disk's partition.
fn part_of(disk: &[u8], number: u32) -> Option<String> {
    let disk = format!("/sys/block/{}", show(disk).strip_prefix("/dev/")?);
    let numbered = |name: &String| {
        let file = format!("{disk}/{name}/partition");
        first_line(&read_small(file.as_bytes())) == number.to_string().as_bytes()
    };
    let part = names_in(&disk).into_iter().find(numbered)?;
    Some(format!("/dev/{part}"))
}

/// Read only: nothing here writes a filesystem, and one that is not clean is left as it is.
fn mount_games(node: &str) -> Result<(), String> {
    let flags = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_NOATIME;
    let what = sys::c_string(node.as_bytes()).map_err(|e| e.to_string())?;
    let mut why = String::new();
    for (kind, options) in [(c"exfat", c""), (c"vfat", c""), (c"ext4", c"noload")] {
        // An older kernel does not know the first.
        for flags in [flags | MS_NOSYMFOLLOW, flags] {
            match mount_at(&what, c"/games", kind, flags, options) {
                Ok(()) => return Ok(()),
                Err(e) => why = e.to_string(),
            }
        }
    }
    Err(why)
}

fn main() {
    // A second time is refused, which is no fault.
    let _ = mount_at(c"dev", c"/dev", c"devtmpfs", MS_NOSUID, c"");
    for (kind, at) in [(c"proc", c"/proc"), (c"sysfs", c"/sys")] {
        let _ = mount_at(kind, at, kind, MS_NOSUID | MS_NODEV | MS_NOEXEC, c"");
    }
    std::panic::set_hook(Box::new(|panic| log(&panic.to_string())));
    let dog = Watchdog::start();

    let conf = read_small(b"/start.conf");
    let device = value_of(&conf, "device").to_vec();
    let layout = value_of(&conf, "layout").to_vec();
    let command_line = read_small(b"/proc/cmdline");
    let nonce = show(word_of(&command_line, "thimsy.start")).into_owned();
    let nonce = u32::from_str_radix(&nonce, 16).unwrap_or(0);
    log(&format!("{}, card layout {}", show(&device), show(&layout)));
    let mut screen = Screen::open(number::int(value_of(&conf, "rotation")));

    // The one card whose record this start is about. A second one with the same record is a copy of it: which of the two
    // U-Boot started from cannot be told, so neither is written.
    let mut language = vec![];
    let began = Instant::now();
    let disk = loop {
        let (mut cards, its) = cards_of(&disks(), nonce);
        language = its.unwrap_or(language);
        screen.set_language(&language);
        if cards.len() == 1 {
            break cards.remove(0);
        }
        dog.moved_on();
        if began.elapsed() > GIVE_UP {
            dog.leave(Leave::PowerOff);
        }
        if began.elapsed() > CARD_WAIT {
            screen.show(Say::OtherCard, 0, "");
            sleep(Duration::from_secs(1));
        } else {
            sleep(Duration::from_millis(50));
        }
    };
    screen.show(Say::Checking, 0, "");
    let until = Instant::now() + Duration::from_secs(1);
    let games = loop {
        let games = part_of(&disk, 6);
        if games.is_some() || Instant::now() >= until {
            break games;
        }
        sleep(Duration::from_millis(50));
    };
    let mounted = games.as_ref().is_some_and(|node| {
        let done = mount_games(node);
        done.map_err(|why| log(&format!("{node} cannot be mounted: {why}")))
            .is_ok()
    });
    let drive = games.filter(|_| mounted).unwrap_or("none".into());
    log(&format!(
        "the card is {}, the games drive {drive}",
        show(&disk)
    ));

    let screen = RefCell::new(screen);
    let end = start_system(&Options {
        disk,
        games: mounted.then(|| b"/games".to_vec()),
        device,
        layout,
        say: Box::new(|what, percent| {
            dog.moved_on();
            // Its text needs the file's name, which comes at the end.
            if what != Say::NeedFile {
                screen.borrow_mut().show(what, percent, "");
            }
        }),
        wait_for_power: Box::new(|| {
            while Power::read(b"").too_low(BATTERY_FLOOR) {
                dog.moved_on();
                screen.borrow_mut().show(Say::LowBattery, 0, "");
                sleep(Duration::from_secs(1));
            }
        }),
        log: Box::new(log),
    });
    let mut screen = screen.borrow_mut();
    match end {
        End::Restart => {
            log("done, restarting");
            dog.leave(Leave::Restart);
        }
        End::CardBad => screen.show(Say::CardBad, 0, ""),
        End::NeedFile(file) => screen.show(Say::NeedFile, 0, &file),
    }
    // A text that waits for the player: the device goes off by itself after a while.
    let until = Instant::now() + GIVE_UP;
    while Instant::now() < until {
        dog.moved_on();
        sleep(Duration::from_secs(1));
    }
    log("switching off");
    dog.leave(Leave::PowerOff);
}
