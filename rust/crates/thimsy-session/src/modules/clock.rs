// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Clock: System > Date & Time's Set Manually, Sync Now and Set via Internet (FEATURE-GAPS S-18, S-2/datetime;
//! DECISIONS.md CU-SESSION-SYS). Root sets the clocks, which Nano (user nano) cannot:
//!
//!   set-time:<epochMs>   the system clock (clock_settime) and the RTC (RTC_SET_TIME on the RTC device, in UTC), as
//!                        Android's "cmd alarm set-time" does
//!   sync-time            one NTP exchange now ("D40time sync": BusyBox "ntpd -n -q", bounded), then the RTC from the
//!                        system clock; answered when it ends
//!
//! Set via Internet is persist.thimsy.time.ntp (Android's global auto_time, through SEAM-SYS's alias): a change starts
//! or stops the NTP daemon ("D40time start" or "stop", one at a time, the newest wins). The kernel sets the system
//! clock from the RTC at boot; while NTP is on, the RTC is written from the system clock again when the session stops
//! (at power-off), so the time NTP set survives a power cycle.
//!
//! Under --fake-hw nothing touches the host's clocks: the system clock and the RTC are the files
//! <root>/run/fake-hw/clock (epoch ms) and <root>/run/fake-hw/rtc ("YYYY-MM-DD HH:MM:SS", UTC).

use std::fs::File;
use std::time::SystemTime;

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::{show, sys as base};

use crate::core::bytes::whole_number;
use crate::core::Ms;
use crate::core::module::{
    Answer, Context, Declarations, Module, Request, SpawnSpec, ok, refuse,
};
use crate::io::proc::exit_code;
use crate::io::sys::{self, RtcTime};
use crate::io::sysfs::Sysfs;

pub fn make() -> Box<dyn Module> {
    Box::new(Clock::default())
}

/// The RTC the kernel reads at boot (CONFIG_RTC_HCTOSYS_DEVICE's default).
/// TODO(Phase 0): on an ARC-D and an ARC-S, check that /dev/rtc0 is the RK817's RTC (/sys/class/rtc/rtc0/name) and that
/// hwclock -r reads it; if a SoC RTC comes first, name the RK817's here or give device.json an "rtc" field.
const RTC_DEVICE: &str = "/dev/rtc0";
/// "0" off; on by default
pub const NTP_KEY: &str = "persist.thimsy.time.ntp";
const TIME_SCRIPT: &str = "/etc/init.d/deferred/D40time";
const DEFERRED_LOG: &str = "/run/thimsy/log/deferred.log";
/// 2000-01-01 to 2100-01-01 (UTC): the RK817's RTC counts 2000 to 2099.
const LEGAL: std::ops::Range<Ms> = 946_684_800_000..4_102_444_800_000;

/// "<epochMs>": decimal digits, within the RTC's years.
pub fn parse_epoch_ms(text: &[u8]) -> Option<Ms> {
    whole_number(text, 15).filter(|ms| LEGAL.contains(ms))
}

/// A time in UTC, as C's gmtime has it.
pub fn utc(seconds: i64) -> RtcTime {
    let (days, of_day) = (seconds.div_euclid(86400), seconds.rem_euclid(86400));
    // The year from 1 March, so that a leap day is a year's last; 400 years have 146097 days, and the first of these
    // begins on 1 March of the year 0.
    let shifted = days + 719_468;
    let (era, day) = (shifted.div_euclid(146_097), shifted.rem_euclid(146_097));
    let year_of_era = (day - day / 1460 + day / 36_524 - day / 146_096) / 365;
    let from_march = day - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    let month_from_march = (5 * from_march + 2) / 153;
    let month = (month_from_march + 2) % 12;
    let year = era * 400 + year_of_era + i64::from(month < 2);
    let leap = year % 4 == 0 && year % 100 != 0 || year % 400 == 0;
    let yearday = if month < 2 {
        from_march - 306
    } else {
        from_march + 59 + i64::from(leap)
    };
    RtcTime {
        second: (of_day % 60) as i32,
        minute: (of_day / 60 % 60) as i32,
        hour: (of_day / 3600) as i32,
        day: (from_march - (153 * month_from_march + 2) / 5 + 1) as i32,
        month: month as i32,
        year: (year - 1900) as i32,
        weekday: (days + 4).rem_euclid(7) as i32,
        yearday: yearday as i32,
        summer: 0,
    }
}

/// "YYYY-MM-DD HH:MM:SS" in UTC, the fake RTC's form.
pub fn utc_text(seconds: i64) -> String {
    let t = utc(seconds);
    format!(
        "{:04}-{:02}-{:02} {:02}:{:02}:{:02}",
        i64::from(t.year) + 1900,
        t.month + 1,
        t.day,
        t.hour,
        t.minute,
        t.second
    )
}

/// Where the clocks are set
#[derive(Default)]
enum Clocks {
    #[default]
    Device,
    /// Under this root, for --fake-hw
    Files(Sysfs),
}

const FAKE_DIR: &str = "/run/fake-hw";
const FAKE_CLOCK: &str = "/run/fake-hw/clock";

fn write_fake(root: &Sysfs, file: &str, text: String) -> Result<(), String> {
    let _ = atomic_file::make_dirs(&root.path(FAKE_DIR), 0o755);
    let options = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    atomic_file::write(&root.path(file), format!("{text}\n").as_bytes(), &options)
        .map_err(|why| why.to_string())
}

impl Clocks {
    fn set_system(&self, ms: Ms) -> Result<(), String> {
        match self {
            Self::Device => sys::set_clock(ms)
                .map_err(|e| format!("clock_settime: {}", base::strerror(base::code(&e)))),
            Self::Files(root) => write_fake(root, FAKE_CLOCK, ms.to_string()),
        }
    }

    fn system(&self) -> Ms {
        if let Self::Files(root) = self
            && let Some(ms) = root.read_int(FAKE_CLOCK).filter(|ms| *ms > 0)
        {
            return ms;
        }
        let since = SystemTime::now().duration_since(SystemTime::UNIX_EPOCH);
        since.map_or(0, |since| since.as_millis() as Ms)
    }

    /// The RTC keeps UTC (the kernel's RTC_HCTOSYS reads it as UTC; Android's alarm HAL writes UTC).
    fn set_rtc(&self, ms: Ms) -> Result<(), String> {
        let seconds = ms / 1000;
        if let Self::Files(root) = self {
            return write_fake(root, "/run/fake-hw/rtc", utc_text(seconds));
        }
        let why = |step: &str, e: std::io::Error| {
            format!("{step}: {}", base::strerror(base::code(&e)))
        };
        let rtc = File::open(RTC_DEVICE).map_err(|e| why(RTC_DEVICE, e))?;
        sys::set_rtc(&rtc, &utc(seconds)).map_err(|e| why("RTC_SET_TIME", e))
    }

    fn keep(&self) -> Result<(), String> {
        self.set_rtc(self.system())
    }
}

#[derive(Default)]
struct Clock {
    clocks: Clocks,
    ntp_on: bool,
    /// "D40time sync" runs, and who waits for it
    syncing: bool,
    waiters: Vec<Request>,
    /// "D40time start" or "stop" runs.
    script_runs: bool,
    /// The newest of the two
    wanted: &'static str,
}

fn time_script(ctx: &Context, action: &str) -> SpawnSpec {
    SpawnSpec {
        log_file: ctx.path(DEFERRED_LOG),
        ..SpawnSpec::new([ctx.path(TIME_SCRIPT), action.into()])
    }
}

impl Clock {
    fn set_time(&self, ctx: &Context, arg: &[u8]) -> Answer {
        let Some(ms) = parse_epoch_ms(arg) else {
            return refuse(format!("bad time '{}'", show(arg)));
        };
        if let Err(why) = self.clocks.set_system(ms) {
            ctx.log(format!("set-time: {why}"));
            return refuse(why);
        }
        ctx.log(format!("clock set to {} UTC", utc_text(ms / 1000)));
        if let Err(why) = self.clocks.set_rtc(ms) {
            // The system clock is set; only the next boot would lose it.
            ctx.log(format!("RTC not written: {why}"));
            ctx.kmsg(format!("set-time: RTC not written: {why}"));
        }
        ok()
    }

    fn start_sync(&mut self, ctx: &Context) -> bool {
        let done = |me: &mut Self, ctx: &Context, _, status| me.sync_done(ctx, exit_code(status));
        if ctx.spawn_then(time_script(ctx, "sync"), done).is_none() {
            return false;
        }
        self.syncing = true;
        ctx.log("sync-time: one NTP exchange");
        true
    }

    fn sync_done(&mut self, ctx: &Context, code: i32) {
        self.syncing = false;
        let result = match code {
            0 => Ok(()),
            1 => Err("no time server answered".to_owned()),
            _ => Err(format!("D40time sync exited {code}")),
        };
        match &result {
            Ok(()) => {
                if let Err(why) = self.clocks.keep() {
                    ctx.log(format!("sync-time: RTC not written: {why}"));
                }
                let now = utc_text(self.clocks.system() / 1000);
                ctx.log(format!("sync-time: the clock is {now} UTC"));
            }
            Err(why) => ctx.log(format!("sync-time: {why}")),
        }
        let answer = result.map_or_else(|why| format!("error:{why}"), |()| "ok".into());
        for request in std::mem::take(&mut self.waiters) {
            ctx.answer(&request, &answer);
        }
    }

    fn run_script(&mut self, ctx: &Context) {
        let action = self.wanted;
        let spec = time_script(ctx, action);
        let started = ctx.spawn_then::<Self>(spec, move |me, ctx, _, status| {
            me.script_runs = false;
            let code = exit_code(status);
            if code != 0 {
                ctx.log(format!("D40time {action} exited {code}"));
            }
            if me.wanted != action {
                me.run_script(ctx); // the switch moved again meanwhile
            }
        });
        self.script_runs = started.is_some();
        if started.is_none() {
            ctx.log(format!("could not run D40time {action}"));
        }
    }
}

impl Module for Clock {
    fn name(&self) -> &'static str {
        "Clock"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb("set-time:").verb("sync-time").watch(NTP_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        if ctx.fake_hw() {
            self.clocks = Clocks::Files(ctx.sysfs().clone());
        }
        self.ntp_on = ctx.value(NTP_KEY) != b"0";
        true
    }

    /// The time NTP kept goes into the RTC before the power goes (the session stops at power-off).
    fn stop(&mut self, ctx: &Context) {
        if self.ntp_on
            && let Err(why) = self.clocks.keep()
        {
            ctx.log(format!("RTC not written at stop: {why}"));
        }
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        if request.name == "set-time:" {
            return self.set_time(ctx, &request.arg);
        }
        if !request.arg.is_empty() {
            return refuse("sync-time takes no argument");
        }
        if !self.syncing && !self.start_sync(ctx) {
            return refuse("cannot run D40time");
        }
        self.waiters.push(request.clone());
        None
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, value: &[u8]) {
        let on = value != b"0";
        if on == self.ntp_on {
            return;
        }
        self.ntp_on = on;
        ctx.log(if on {
            "Set via Internet on: starting ntpd"
        } else {
            "Set via Internet off: stopping ntpd"
        });
        self.wanted = if on { "start" } else { "stop" };
        if !self.script_runs {
            self.run_script(ctx);
        }
    }
}
