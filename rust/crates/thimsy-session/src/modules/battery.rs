// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Battery (SESSION-POWER; FEATURE-GAPS Y-6; DECISIONS.md CU-SESSION-POWER): the low-battery warning and the shutdown
//! of an empty battery, the work Android's system_server and health HAL do in Nano mode.
//!
//!   warning  while not on outside power, once when the level falls to 20 % and once more at 10 %, as the shared
//!            banner's battery_low notice ("Battery low: N% left"). Outside power, or the level climbing back 5 over 20
//!            %, starts again: a level that jitters at 20 % warns once (Android's BatteryWarner rule, written from its
//!            description).
//!   empty    the level at 0 %, or the voltage under device.json's power.shutdown_mv, while not on outside power, or on
//!            a charger too weak for the game (the battery still says "Discharging"; Android's BatteryService powers
//!            off at 0 % on one too): read again 10 s later; still so, the notice, and 3 s after it the orderly
//!            power-off (the session's poweroff verb: the game closed first). A plug-in in between stops it and the 10
//!            s start again: RK817's driver takes up to 8 s to say that the battery charges. A level that is no longer
//!            empty when the 3 s are over stops it as well: the device may have slept in them, and RK817's driver puts
//!            a drifted level right at the wake.
//!
//! The supplies are read from /sys/class/power_supply on each power_supply uevent and every 60 s (drivers that send no
//! uevent when the level moves), and after each wake. The 60 s timer is no added wake-up: the session's loop already
//! wakes at least once a minute.
//!
//! A notice is what Android's ThimsyPromptService writes for Nano's banner (nano-144 d3c5bbe2): toast.json
//! ({"v":1,"gen":N,"kind":"notice","key":...,"arg":...,"duration_ms":...}) in Nano's prompt folder, then
//! sys.gammaos.prompt.toast set to N. Nano reads it with its shared codec (NanoPrompt.h, parseToast); the session
//! writes the format from its documented shape (I5).

use std::fs::OpenOptions;
use std::io;
use std::os::fd::OwnedFd;
use std::os::unix::fs::{FileExt, OpenOptionsExt};

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::uevent::Uevent;
use thimsy_base::{show, sys};

use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module, SleepPhase};
use crate::io::sysfs::{Sysfs, parse_int, text};

pub fn make() -> Box<dyn Module> {
    Box::new(Battery::default())
}

// ---- The power supplies ---------------------------------------------------------------------------------------------

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Supplies {
    /// The name ("battery", "BAT0") of the first supply of type Battery that is present
    pub battery: Option<Vec<u8>>,
    /// Its capacity (else charge_now / charge_full), 0 to 100
    pub percent: Option<i32>,
    /// Its status: "Charging", "Discharging", "Full", ...
    pub status: Vec<u8>,
    /// Its voltage_now in microvolts
    pub voltage_uv: Option<i64>,
    /// A supply that is not a battery is online; where none of them says, the battery charges or is full.
    pub external_power: bool,
    /// The supplies that are not batteries, by name
    pub chargers: Vec<Vec<u8>>,
}

const SUPPLY_DIR: &[u8] = b"/sys/class/power_supply/";

/// /sys/class/power_supply under the session's root.
pub fn read_supplies(sysfs: &Sysfs) -> Supplies {
    let mut s = Supplies::default();
    let mut charger_told = false;
    for name in sysfs.list(SUPPLY_DIR) {
        let word = |attribute: &str| {
            let line = sysfs.read_line(text([SUPPLY_DIR, &name, b"/", attribute.as_bytes()]))?;
            Some(line.trim_ascii().to_vec())
        };
        let number = |attribute: &str| parse_int(&word(attribute)?);
        let kind = word("type").unwrap_or_default();
        // A pad's or a mouse's own battery (hid-playstation, hid-nintendo, Bluetooth HID) says scope Device: neither
        // the console's battery nor its charger.
        if word("scope").as_deref() == Some(b"Device") {
            continue;
        }
        if kind == b"Battery" {
            if s.battery.is_some() || number("present") == Some(0) {
                continue;
            }
            let share = |now: &str, full: &str| {
                let (now, full) = (number(now)?, number(full)?);
                (full > 0).then(|| now.saturating_mul(100) / full)
            };
            s.percent = number("capacity")
                .or_else(|| share("charge_now", "charge_full"))
                .or_else(|| share("energy_now", "energy_full"))
                .map(|percent| percent.clamp(0, 100) as i32);
            s.status = word("status").unwrap_or_default();
            s.voltage_uv = number("voltage_now").filter(|v| *v >= 0);
            s.battery = Some(name);
        } else if !kind.is_empty() {
            // online is 1, or 2 for a USB PD source on some drivers.
            if let Some(online) = number("online") {
                charger_told = true;
                s.external_power |= online != 0;
            }
            s.chargers.push(name);
        }
    }
    // The battery's word only where no charger gives one: RK817's driver tells of a pulled charger first and reads the
    // battery's new status after it, and no second event follows.
    s.external_power |= !charger_told && s.says_charging();
    s
}

impl Supplies {
    fn says_charging(&self) -> bool {
        self.status == b"Charging" || self.status == b"Full"
    }

    /// The battery is empty: found, going down (not on outside power, or "Discharging" all the same), and at 0 % or
    /// under `shutdown_mv` (0: by the level only).
    pub fn empty(&self, shutdown_mv: i32) -> bool {
        let goes_down = !self.external_power || self.status == b"Discharging";
        let least = i64::from(shutdown_mv) * 1000;
        self.battery.is_some()
            && goes_down
            && (self.percent == Some(0) || self.voltage_uv.is_some_and(|uv| uv < least))
    }
}

/// For the log: "battery 3%, 3390 mV, Discharging".
impl std::fmt::Display for Supplies {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{} ", show(self.battery.as_deref().unwrap_or_default()))?;
        match self.percent {
            Some(percent) => write!(f, "{percent}%")?,
            None => f.write_str("?%")?,
        }
        if let Some(uv) = self.voltage_uv {
            write!(f, ", {} mV", uv / 1000)?;
        }
        if !self.status.is_empty() {
            write!(f, ", {}", show(&self.status))?;
        }
        Ok(())
    }
}

// ---- The warning ----------------------------------------------------------------------------------------------------

const LOW_PERCENT: i32 = 20;
const CRITICAL_PERCENT: i32 = 10;
/// Over LOW_PERCENT: the warnings start again.
const REARM_ABOVE: i32 = 5;

#[derive(Debug, Default)]
pub struct Warner {
    /// The lowest threshold warned about since the last re-arm
    warned: Option<i32>,
}

impl Warner {
    /// The threshold warned about now, if any. `level`: 0 to 100, None when unknown; `plugged`: outside power.
    pub fn update(&mut self, level: Option<i32>, plugged: bool) -> Option<i32> {
        let level = level?;
        if plugged || level >= LOW_PERCENT + REARM_ABOVE {
            self.warned = None;
            return None;
        }
        let under = [CRITICAL_PERCENT, LOW_PERCENT]
            .into_iter()
            .find(|t| level <= *t)?;
        if self.warned.is_some_and(|warned| warned <= under) {
            return None;
        }
        self.warned = Some(under);
        self.warned
    }
}

// ---- Nano's banner notices ------------------------------------------------------------------------------------------

/// Android's prompt folder (/data/system/nano_prompt) through the /data link (path-roots.json).
pub const PROMPT_DIR: &str = "/storage/.config/thimsy/data/system/nano_prompt";
pub const TOAST_KEY: &str = "sys.gammaos.prompt.toast";
/// Android's NOTICE_MS
pub const NOTICE_MS: Ms = 4000;
/// Toast.LENGTH_SHORT, as gammapad's toasts
pub const TOAST_MS: Ms = 2000;

/// A JSON string for a text the session made (keys and numbers), escaped all the same. Other bytes stay as they are.
fn json_string(text: &[u8]) -> Vec<u8> {
    let mut out = vec![b'"'];
    for &c in text {
        match c {
            b'"' | b'\\' => out.extend([b'\\', c]),
            0..0x20 => out.extend(format!("\\u{c:04x}").bytes()),
            _ => out.push(c),
        }
    }
    out.push(b'"');
    out
}

fn banner_json(generation: i64, kind: &str, texts: &[(&str, &[u8])], duration: Ms) -> Vec<u8> {
    let mut out = format!("{{\"v\":1,\"gen\":{generation},\"kind\":\"{kind}\"").into_bytes();
    for (name, value) in texts {
        out.extend(format!(",\"{name}\":").bytes());
        out.extend(json_string(value));
    }
    // What Nano accepts
    let duration = duration.clamp(500, 10_000);
    out.extend(format!(",\"duration_ms\":{duration}}}").bytes());
    out
}

/// toast.json's text for a notice.
pub fn notice_json(generation: i64, key: &str, arg: impl AsRef<[u8]>, duration: Ms) -> Vec<u8> {
    let texts = [("key", key.as_bytes()), ("arg", arg.as_ref())];
    banner_json(generation, "notice", &texts, duration)
}

/// toast.json's text for a program's own words, shown as they are (Android's toasts, not translated).
pub fn toast_json(generation: i64, words: &str, duration: Ms) -> Vec<u8> {
    let texts = [("text", words.as_bytes())];
    banner_json(generation, "toast", &texts, duration)
}

/// The generation after the one that [`TOAST_KEY`] holds ("<generation>" or "<generation>|hide").
pub fn next_toast_generation(current: &[u8]) -> i64 {
    let mut generation = 0;
    for c in current.iter().take_while(|c| c.is_ascii_digit()) {
        if generation >= 1_000_000_000_000 {
            break;
        }
        generation = generation * 10 + i64::from(c - b'0');
    }
    generation + 1
}

/// Writes toast.json and sets [`TOAST_KEY`]. False (logged) when the file could not be written.
pub fn write_notice(ctx: &Context, key: &str, arg: impl AsRef<[u8]>, duration: Ms) -> bool {
    let arg = arg.as_ref();
    let what = if arg.is_empty() {
        format!("notice {key}")
    } else {
        format!("notice {key} {}", show(arg))
    };
    write_banner(ctx, &what, |generation| {
        notice_json(generation, key, arg, duration)
    })
}

/// The same with a toast's text, for [`TOAST_MS`].
pub fn write_toast(ctx: &Context, words: &str) -> bool {
    write_banner(ctx, &format!("toast \"{words}\""), |generation| {
        toast_json(generation, words, TOAST_MS)
    })
}

/// toast.json holding what `json` makes of the next generation, then its number in the key. `what` names it in the log.
fn write_banner(ctx: &Context, what: &str, json: impl Fn(i64) -> Vec<u8>) -> bool {
    let generation =
        next_toast_generation(&ctx.value(TOAST_KEY));
    let dir = ctx.path(PROMPT_DIR);
    if let Err(why) = write_banner_file(&dir, &json(generation)) {
        ctx.log(format!("cannot write the {what}: {why}"));
        return false;
    }
    ctx.set(TOAST_KEY, generation.to_string());
    ctx.log(format!("{what} (banner {generation})"));
    true
}

fn write_banner_file(dir: &[u8], json: &[u8]) -> Result<(), String> {
    atomic_file::make_dirs(dir, 0o755).map_err(|_| format!("cannot make {}", show(dir)))?;
    // Nano reads it (as root today, as nano once OA-27 lands): readable by everyone, on the data partition, not fsynced
    // (a notice lost in a power cut is nothing to keep).
    let options = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    let file = text([dir, b"/toast.json"]);
    // On a full disk the new file has no room (root's reserve is only on newer cards, CU-DATA-ROOM-4): then the last
    // banner's file takes the text.
    atomic_file::write(&file, json, &options)
        .or_else(|why| write_in_place(&file, json).map_err(|_| why.to_string()))
}

/// Writes the text into the file that is there, over what it holds: that takes no new room, so it works on a full disk.
/// Nothing reads toast.json between two generations, so no reader sees half of it.
fn write_in_place(path: &[u8], text: &[u8]) -> io::Result<()> {
    let file = OpenOptions::new()
        .write(true)
        .custom_flags(sys::O_NOFOLLOW)
        .open(thimsy_base::path(path))?;
    if file.write_at(text, 0)? != text.len() {
        return Err(io::ErrorKind::WriteZero.into());
    }
    file.set_len(text.len() as u64)?;
    sys::close_checked(OwnedFd::from(file))
}

// ---- The module -----------------------------------------------------------------------------------------------------

const EMPTY_CONFIRM: Ms = 10_000;
const SHUTDOWN_DELAY: Ms = 3000;
const POLL: Ms = 60_000;

const TIMER_POLL: i32 = 1;
const TIMER_CONFIRM: i32 = 2;
const TIMER_SHUTDOWN: i32 = 3;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
enum State {
    #[default]
    NotEmpty,
    Confirming,
    ShuttingDown,
    Done,
}

#[derive(Default)]
struct Battery {
    /// device.json's power.shutdown_mv; 0: by the level only
    shutdown_mv: i32,
    warner: Warner,
    state: State,
    /// Outside power at the last read
    on_power: bool,
}

/// No warning and no power-off while the battery itself says that it charges, whatever the charger says: after an
/// unplug that status is seconds old at most, and the 60 s read finds it gone.
fn read_carefully(ctx: &Context) -> Supplies {
    let mut s = read_supplies(ctx.sysfs());
    s.external_power |= s.says_charging();
    s
}

impl Battery {
    /// Outside power that came since the last read, or that charges the battery now, stops an empty shutdown under way;
    /// true when it did. A charger that was there all along and is too weak does not.
    fn stop_for_power(&mut self, ctx: &Context, s: &Supplies) -> bool {
        let came = s.external_power && !self.on_power;
        self.on_power = s.external_power;
        if !s.external_power || !came && s.empty(self.shutdown_mv) {
            return false;
        }
        if !matches!(self.state, State::Confirming | State::ShuttingDown) {
            return false;
        }
        ctx.cancel_timer(TIMER_CONFIRM);
        ctx.cancel_timer(TIMER_SHUTDOWN);
        self.state = State::NotEmpty;
        ctx.log("outside power came: no power-off");
        true
    }

    /// Whether an empty shutdown under way goes on. A battery that no longer reads empty stops it as outside power
    /// does. Read as empty again later, it gets the whole confirmation again.
    fn still_empty(&mut self, ctx: &Context, s: &Supplies) -> bool {
        if self.stop_for_power(ctx, s) {
            self.evaluate(ctx);
            return false;
        }
        if !s.empty(self.shutdown_mv) {
            self.state = State::NotEmpty;
            ctx.log(format!("the battery is not empty after all ({s})"));
            return false;
        }
        true
    }

    fn evaluate(&mut self, ctx: &Context) {
        let s = read_carefully(ctx);
        if s.battery.is_none() {
            // Mains only, or no battery driver: nothing to warn about
            return;
        }
        if let Some(threshold) = self.warner.update(s.percent, s.external_power) {
            let percent = s.percent.unwrap_or(0).to_string();
            ctx.log(format!("battery at {percent}%: the {threshold} % warning"));
            write_notice(ctx, "battery_low", percent, NOTICE_MS);
        }
        self.stop_for_power(ctx, &s);
        if self.state == State::NotEmpty && s.empty(self.shutdown_mv) {
            self.state = State::Confirming;
            ctx.log(format!(
                "the battery reads empty ({s}): reading it again in {} s",
                EMPTY_CONFIRM / 1000
            ));
            ctx.set_timer_in(TIMER_CONFIRM, EMPTY_CONFIRM);
        }
    }
}

impl Module for Battery {
    fn name(&self) -> &'static str {
        "Battery"
    }

    fn declare(&self, wants: &mut Declarations) {
        // After the wake, before Nano hears it is awake: a level that fell while asleep warns at once.
        wants
            .uevents("power_supply")
            .sleep_step(SleepPhase::PostWake, 850, "read");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        let mv = ctx.device()["power"]["shutdown_mv"].as_int();
        self.shutdown_mv = mv.and_then(|mv| i32::try_from(mv).ok()).map_or(0, |mv| mv.max(0));
        self.evaluate(ctx);
        ctx.set_timer_in(TIMER_POLL, POLL);
        true
    }

    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        self.evaluate(ctx);
    }

    fn on_sleep_step(&mut self, ctx: &Context, _phase: SleepPhase, _id: &str) {
        self.evaluate(ctx);
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        match (id, self.state) {
            (TIMER_POLL, _) => {
                self.evaluate(ctx);
                ctx.set_timer_in(TIMER_POLL, POLL);
            }
            (TIMER_CONFIRM, State::Confirming) => {
                let s = read_carefully(ctx);
                if !self.still_empty(ctx, &s) {
                    return;
                }
                self.state = State::ShuttingDown;
                ctx.kmsg(format!(
                    "battery empty ({s}): powering off in {} s",
                    SHUTDOWN_DELAY / 1000
                ));
                let percent = s.percent.unwrap_or(0).to_string();
                write_notice(ctx, "battery_low", percent, NOTICE_MS);
                ctx.set_timer_in(TIMER_SHUTDOWN, SHUTDOWN_DELAY);
            }
            (TIMER_SHUTDOWN, State::ShuttingDown) => {
                // Read again: Power may have been tapped during the notice, and the gauge put right in that sleep.
                let s = read_carefully(ctx);
                if self.still_empty(ctx, &s) {
                    self.state = State::Done;
                    // The orderly one: the game is closed first (session.rs).
                    ctx.request("poweroff");
                }
            }
            _ => {}
        }
    }
}
