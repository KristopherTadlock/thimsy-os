// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The charge screen's rules (FEATURE-GAPS Y-10; DECISIONS.md CU-CHARGE-SCREEN), written from what Android's off-mode
//! charger does in Thimsy's build (healthd's charger mode with Thimsy's "?" fix, README "Charging while off"), not from
//! its code. Readings, key presses and "now" come in; what to show and when to end come out. screen.rs does the
//! drawing, the panel and the waiting.
//!
//!   screen   on at the start, at a Power press, when the charger is plugged in or pulled, and when the battery is
//!            first read after it could not be (its driver loads late: Thimsy's "?" fix on the RG Cube). Off
//!            `screen_on` after the last of those, or after Power is let go. While on, a reading that changes what is
//!            drawn (level, status, plugged) redraws it.
//!   boot     Power held for `hold` (Android's charger: 2 s): [`Exit::Boot`], and the session starts Nano.
//!   unplug   the charger out: the screen comes on, and if it is still out `unplug` later (Android's charger: 10 s)
//!            [`Exit::PowerOff`]. Plugged back in before then: charging goes on.
//!   reads    the supplies are read at each power_supply uevent (screen.rs) and every `poll` (30 s; `read_supplies` in
//!            the output), every `search` (1 s) while the battery is not found yet, for `search_for` at most; and once
//!            more when the unplug deadline comes.
//!   suspend  with it on, the device may suspend while the screen is off, Power is up, the charger is in and no
//!            deadline but the poll is pending (`should_suspend`; screen.rs sets the RTC alarm for the poll). Off by
//!            default (the session's kChargeSuspend).

use super::{Ms, NEVER};

#[derive(Clone, Copy, Debug)]
pub struct ChargeConfig {
    /// A guess at Android's animation length; Phase 0 compares (CU-CHARGE-SCREEN-5)
    pub screen_on: Ms,
    /// Android's POWER_ON_KEY_TIME
    pub hold: Ms,
    /// Android's UNPLUGGED_SHUTDOWN_TIME
    pub unplug: Ms,
    /// The plan's refresh
    pub poll: Ms,
    /// The battery's read while it is not found
    pub search: Ms,
    /// How long the fast read goes on
    pub search_for: Ms,
    pub suspend: bool,
}

impl Default for ChargeConfig {
    fn default() -> Self {
        Self {
            screen_on: 8000,
            hold: 2000,
            unplug: 10000,
            poll: 30000,
            search: 1000,
            search_for: 60000,
            suspend: false,
        }
    }
}

/// What the power supplies say (supply.rs reads it).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Reading {
    /// A present battery
    pub battery_found: bool,
    /// 0 to 100; None: unknown
    pub percent: Option<u8>,
    /// The battery's status ("Charging", "Full", "Discharging", ...)
    pub status: Vec<u8>,
    /// Outside power (supply.rs)
    pub online: bool,
}

impl Reading {
    /// The level of a battery that is there.
    pub fn level(&self) -> Option<u8> {
        self.percent.filter(|_| self.battery_found)
    }

    pub fn known(&self) -> bool {
        self.level().is_some()
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Exit {
    Boot,
    PowerOff,
}

impl std::fmt::Display for Exit {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Self::Boot => "boot",
            Self::PowerOff => "poweroff",
        })
    }
}

/// What a call asks of screen.rs, in this order: end (`exit`), switch the screen (`screen_changed`: `screen_on` says to
/// what; draw first when it comes on), redraw a screen that stays on, and read the supplies again (then call `supply`).
#[derive(Clone, Copy, Debug, Default)]
pub struct Output {
    pub exit: Option<Exit>,
    pub screen_changed: bool,
    pub screen_on: bool,
    pub redraw: bool,
    pub read_supplies: bool,
}

pub struct ChargeCore {
    config: ChargeConfig,
    reading: Reading,
    started: bool,
    /// The battery was read once: a later unknown reading does not light the screen again.
    known_seen: bool,
    screen_on: bool,
    key_down: bool,
    start_at: Ms,
    off_at: Ms,
    hold_at: Ms,
    unplug_at: Ms,
    poll_at: Ms,
    exit: Option<Exit>,
}

impl ChargeCore {
    pub fn new(config: ChargeConfig) -> Self {
        Self {
            config,
            reading: Reading::default(),
            started: false,
            known_seen: false,
            screen_on: false,
            key_down: false,
            start_at: 0,
            off_at: NEVER,
            hold_at: NEVER,
            unplug_at: NEVER,
            poll_at: NEVER,
            exit: None,
        }
    }

    pub fn start(&mut self, now: Ms, reading: Reading) -> Output {
        let mut out = Output::default();
        self.started = true;
        self.start_at = now;
        self.known_seen = reading.known();
        self.reading = reading;
        self.light(now, &mut out);
        // Started with no charger in (pulled while the system came up): the same as an unplug.
        if !self.reading.online {
            self.unplug_at = now + self.config.unplug;
        }
        self.poll_at = now + self.poll_period(now);
        out
    }

    /// A Power press (`down`) or release. Autorepeats are io/keys.rs's to drop.
    pub fn power_key(&mut self, now: Ms, down: bool) -> Output {
        let mut out = self.unchanged();
        // Also nothing to do: a second press without a release (the first one counts), and a release whose press was
        // not seen.
        if !self.running() || down == self.key_down {
            return out;
        }
        self.key_down = down;
        if down {
            self.hold_at = now + self.config.hold;
            self.light(now, &mut out);
        } else {
            self.hold_at = NEVER;
            // The screen stays on its whole time from the release, as from a short press.
            if self.screen_on {
                self.off_at = now + self.config.screen_on;
            }
        }
        out
    }

    /// A fresh reading (after a uevent, or when an output asked for one).
    pub fn supply(&mut self, now: Ms, reading: Reading) -> Output {
        let mut out = self.unchanged();
        if !self.running() {
            return out;
        }
        let old = std::mem::replace(&mut self.reading, reading);
        let online = self.reading.online;
        let became_known = !self.known_seen && self.reading.known();
        self.known_seen |= became_known;
        self.poll_at = now + self.poll_period(now);
        if old.online != online {
            self.unplug_at = if online {
                NEVER
            } else {
                now + self.config.unplug
            };
            self.light(now, &mut out);
        } else if became_known {
            // The battery's driver came after the start: the level replaces the "?" once.
            self.light(now, &mut out);
        } else if self.screen_on && old != self.reading {
            out.redraw = true;
        }
        // Still out when the unplug deadline came: power off.
        if !online && now >= self.unplug_at {
            return self.end(Exit::PowerOff);
        }
        out
    }

    /// The time moved on: the deadlines that are due.
    pub fn tick(&mut self, now: Ms) -> Output {
        let mut out = self.unchanged();
        if !self.running() {
            return out;
        }
        if self.key_down && now >= self.hold_at {
            return self.end(Exit::Boot);
        }
        if self.screen_on && now >= self.off_at {
            self.screen_on = false;
            self.off_at = NEVER;
            out.screen_changed = true;
            out.screen_on = false;
        }
        // A fresh reading decides the unplug (`supply` powers off when it is still out).
        if now >= self.poll_at || now >= self.unplug_at {
            out.read_supplies = true;
            self.poll_at = now + self.poll_period(now);
        }
        out
    }

    /// The earliest deadline ([`NEVER`]: none).
    pub fn next_deadline(&self) -> Ms {
        if !self.running() {
            return NEVER;
        }
        // Those of a key that is up and of a screen that is off are NEVER.
        self.poll_at
            .min(self.hold_at)
            .min(self.off_at)
            .min(self.unplug_at)
    }

    pub fn should_suspend(&self) -> bool {
        self.config.suspend
            && self.running()
            && !self.screen_on
            && !self.key_down
            && self.unplug_at == NEVER
            && self.reading.online
            && self.known_seen
    }

    /// The kernel refused a suspend: stay up from now on.
    pub fn disable_suspend(&mut self) {
        self.config.suspend = false;
    }

    pub fn reading(&self) -> &Reading {
        &self.reading
    }

    pub fn screen_on(&self) -> bool {
        self.screen_on
    }

    pub fn exited(&self) -> Option<Exit> {
        self.exit
    }

    #[cfg(test)]
    pub fn key_down(&self) -> bool {
        self.key_down
    }

    #[cfg(test)]
    pub fn config(&self) -> &ChargeConfig {
        &self.config
    }

    /// Between the start and the end.
    fn running(&self) -> bool {
        self.started && self.exit.is_none()
    }

    /// The answer that asks for nothing.
    fn unchanged(&self) -> Output {
        Output {
            screen_on: self.screen_on,
            ..Output::default()
        }
    }

    /// The screen on, or kept on, for its whole time from now.
    fn light(&mut self, now: Ms, out: &mut Output) {
        if !self.screen_on {
            self.screen_on = true;
            out.screen_changed = true;
        }
        out.screen_on = true;
        out.redraw = true;
        self.off_at = now + self.config.screen_on;
    }

    fn poll_period(&self, now: Ms) -> Ms {
        if !self.known_seen && now - self.start_at < self.config.search_for {
            self.config.search
        } else {
            self.config.poll
        }
    }

    fn end(&mut self, exit: Exit) -> Output {
        self.exit = Some(exit);
        Output {
            exit: self.exit,
            ..self.unchanged()
        }
    }
}
