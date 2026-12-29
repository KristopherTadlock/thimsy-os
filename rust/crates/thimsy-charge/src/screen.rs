// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The charge screen's loop: one thread and one poll over the power key's devices, the uevent socket and the signals,
//! with a timeout to the core's next deadline. Nothing runs between those: with the panel off the program sleeps until
//! a key, a uevent or the 30 s read (or, with --suspend, the device suspends until the RTC alarm).

use std::os::fd::{AsRawFd, OwnedFd};

use thimsy_base::process::read_signal;
use thimsy_base::sys::{self, POLLERR, POLLHUP, POLLIN, POLLNVAL, PollFd};
use thimsy_base::{show, socket};

use crate::core::args::{Args, EXIT_BOOT, EXIT_ERROR, EXIT_POWER_OFF};
use crate::core::charge::{ChargeCore, Exit, Output, Reading};
use crate::core::picture::draw_charge_screen;
use crate::core::supply::read_supply;
use crate::core::{Ms, NEVER};
use crate::io::display::Display;
use crate::io::keys::{Batch, PowerKeys};
use crate::io::power::{set_backlight_power, suspend_for};
use crate::io::uevents::drain_power_supply;
use crate::{say, why};

/// CLOCK_BOOTTIME: a suspend counts, so a deadline set before it is not pushed back.
fn boot_now() -> Ms {
    (sys::seconds_up() * 1000.0) as Ms
}

fn describe(reading: &Reading) -> String {
    let mut text = match reading.level() {
        Some(percent) => format!("{percent}%"),
        None => "battery unknown".into(),
    };
    if !reading.status.is_empty() {
        text += &format!(", {}", show(&reading.status));
    }
    text += if reading.online {
        ", on outside power"
    } else {
        ", no outside power"
    };
    text
}

/// Shows the screen until Power is held, the charger stays out or it cannot go on; returns the exit code. Every path
/// the program opens is under `root`, and `signals` has those that stop it.
pub fn run(args: Args, root: Vec<u8>, signals: OwnedFd) -> u8 {
    let display = match Display::open(&root, &args.card) {
        Ok(display) => display,
        Err(e) => {
            say(&format!("no panel: {e}"));
            return EXIT_ERROR;
        }
    };
    say(&format!(
        "panel {}, {}x{}, rotation {}",
        display.name(),
        display.width(),
        display.height(),
        args.rotation
    ));
    let keys = match PowerKeys::open(&root, &args.power_key) {
        Ok(keys) => keys,
        Err(e) => {
            // With no power key nobody could start the device from here: boot on instead.
            say(&format!("no power key: {e}"));
            return EXIT_ERROR;
        }
    };
    let uevents = socket::uevents()
        .inspect_err(|e| {
            let why = why(e);
            say(&format!(
                "uevent socket: {why}; the supplies are read every 30 s only"
            ));
        })
        .ok();
    let mut screen = Screen {
        uevents,
        keys,
        display,
        core: ChargeCore::new(args.config),
        rotation: args.rotation,
        root,
        signals,
        stopped: false,
        failed: false,
    };
    screen.start();
    while screen.core.exited().is_none() && !screen.stopped() && !screen.failed {
        if screen.core.should_suspend() {
            screen.suspend();
        }
        screen.wait_and_handle();
    }
    screen.finish()
}

struct Screen {
    uevents: Option<OwnedFd>,
    keys: PowerKeys,
    display: Display,
    core: ChargeCore,
    rotation: i32,
    root: Vec<u8>,
    signals: OwnedFd,
    stopped: bool,
    failed: bool,
}

impl Screen {
    fn start(&mut self) {
        let first = read_supply(&self.root);
        say(&format!("start: {}", describe(&first)));
        let out = self.core.start(boot_now(), first);
        self.apply(out);
        // Held since before the key was opened: its 2 s run from here.
        if self.keys.down_at_open() {
            self.power_key(boot_now(), true);
        }
    }

    /// The session asked it to stop (SIGTERM).
    fn stopped(&mut self) -> bool {
        self.stopped |= read_signal(&self.signals).is_some();
        self.stopped
    }

    fn suspend(&mut self) {
        let wait = self.core.next_deadline() - boot_now();
        if let Err(e) = suspend_for(&self.root, (wait + 999) / 1000) {
            say(&format!("no suspend: {e}; staying up from now on"));
            self.core.disable_suspend();
            return;
        }
        // Back from the suspend: what changed meanwhile (a key's press waits in its queue).
        self.read_supplies(boot_now());
    }

    fn wait_and_handle(&mut self) {
        let uevents = self.uevents.as_ref().map(AsRawFd::as_raw_fd);
        // A signal only ends the wait: the loop asks for it.
        let watched = self.keys.fds().chain(uevents);
        let mut fds: Vec<_> = watched
            .chain([self.signals.as_raw_fd()])
            .map(|fd| PollFd {
                fd,
                events: POLLIN,
                revents: 0,
            })
            .collect();
        let timeout = match self.core.next_deadline() {
            NEVER => -1,
            deadline => (deadline - boot_now()).clamp(0, i32::MAX.into()) as i32,
        };
        if let Err(e) = sys::poll_fds(&mut fds, timeout) {
            say(&format!("poll: {}", why(&e)));
            self.failed = true;
            return;
        }
        let now = boot_now();
        fds.pop();
        for PollFd { fd, revents, .. } in fds {
            if revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL) == 0 {
                continue;
            }
            if Some(fd) == uevents {
                if drain_power_supply(fd) {
                    self.read_supplies(now);
                }
                continue;
            }
            // A key device in error or gone stays readable for poll forever: read what it still has, then drop it, or
            // the loop would spin.
            let ok = revents & POLLNVAL == 0 && self.read_keys(fd, now);
            if !ok || revents & (POLLERR | POLLHUP) != 0 {
                say(&format!("power key device {fd} failed: dropped"));
                self.keys.drop_device(fd);
            }
        }
        if self.keys.is_empty() && !self.failed && self.core.exited().is_none() {
            // As with no power key at the start: nobody could start the device from here.
            say("no power key left");
            self.failed = true;
            return;
        }
        let out = self.core.tick(boot_now());
        self.apply(out);
    }

    /// Reads what a device has pending, each batch handled before the next is read: a release that comes while a press
    /// lights the panel still counts. False when the device failed.
    fn read_keys(&mut self, fd: i32, now: Ms) -> bool {
        loop {
            match self.keys.read(fd) {
                Batch::Keys(presses) => {
                    for down in presses {
                        self.power_key(now, down);
                    }
                }
                Batch::Dry => return true,
                Batch::Failed => return false,
            }
        }
    }

    fn power_key(&mut self, now: Ms, down: bool) {
        let out = self.core.power_key(now, down);
        self.apply(out);
    }

    fn read_supplies(&mut self, now: Ms) {
        let out = self.core.supply(now, read_supply(&self.root));
        self.apply(out);
    }

    fn apply(&mut self, out: Output) {
        if out.exit.is_some() || self.failed {
            return;
        }
        if out.screen_changed && out.screen_on {
            self.draw();
            if let Err(e) = self.display.on() {
                say(&e);
                self.failed = true;
                return;
            }
            set_backlight_power(&self.root, true);
        } else if out.screen_changed {
            set_backlight_power(&self.root, false);
            if let Err(e) = self.display.off() {
                say(&e);
            }
        } else if out.redraw && self.core.screen_on() {
            self.draw();
        }
        if out.read_supplies {
            self.read_supplies(boot_now());
        }
    }

    fn draw(&mut self) {
        let mut canvas = self.display.canvas(self.rotation);
        draw_charge_screen(&mut canvas, self.core.reading());
    }

    fn finish(mut self) -> u8 {
        let about = describe(self.core.reading());
        match self.core.exited() {
            Some(Exit::Boot) => {
                // The panel and its backlight on for Nano, which draws over this frame.
                self.draw();
                if let Err(e) = self.display.on() {
                    say(&e);
                }
                set_backlight_power(&self.root, true);
                say(&format!("Power held: the normal boot goes on ({about})"));
                EXIT_BOOT
            }
            Some(Exit::PowerOff) => {
                say(&format!("the charger stayed out: powering off ({about})"));
                EXIT_POWER_OFF
            }
            None => {
                // Stopped (SIGTERM from the session) or failed: the backlight back on for whatever comes next.
                set_backlight_power(&self.root, true);
                say(if self.stopped() {
                    "stopped"
                } else {
                    "failed: the session boots on"
                });
                EXIT_ERROR
            }
        }
    }
}
