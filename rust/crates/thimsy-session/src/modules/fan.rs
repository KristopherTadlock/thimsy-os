// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Fan: Quick Menu > Device > Fan Speed and the Toolbox's Fan Speed (FEATURE-GAPS S-5; DECISIONS.md CU-SESSION-SYS).
//! persist.gammaos.fan_mode, Android's key, on a device whose device.json has a "fan" block
//! (linux/schema/device.d/fan.schema.json; Cap::Fan is ro.thimsy.device.fan, which thimsy-prop derives from the block):
//!
//!   off    the PWM at 0
//!   max    the PWM at the block's max
//!   cool   the session's curve "cool" (device.json's, else [`DEFAULT_COOL`]): the temperature read every 2 s and the
//!          PWM set from it
//!   auto   (the default, and any other value) the kernel's own control: pwm_enable set to the block's auto_enable; a
//!          device with no kernel control (no auto_enable) or with an "auto" curve gets the session's loop with that
//!          curve (else [`DEFAULT_AUTO`])
//!
//! The loop runs only in a mode that needs it: off, max and kernel-controlled auto set the fan once and add no wake-up.
//! A wake sets the fan again (a post-wake sleep step): some PWM drivers lose their state in a suspend. A temperature
//! that cannot be read runs the fan at max.

use thimsy_base::json::Value;
use thimsy_base::show;

use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module, SleepPhase, rank};
use crate::io::sysfs::{Sysfs, parse_int, text};

pub fn make() -> Box<dyn Module> {
    Box::new(Fan(None))
}

pub const MODE_KEY: &str = "persist.gammaos.fan_mode";
pub const INTERVAL: Ms = 2000;
/// A falling temperature lowers the fan 3 °C late.
const HYSTERESIS_MILLI_C: i64 = 3000;

/// A temperature in °C, and a percent: 0 is off, otherwise a share of min..max.
pub type Point = (i64, i64);

/// The built-in curves are guesses, as [`Config`]'s defaults. This one starts early and is at full speed by 70 °C.
pub const DEFAULT_COOL: &[Point] = &[(40, 30), (50, 50), (60, 75), (70, 100)];
/// Quiet until 50 °C, full speed by 80 °C.
pub const DEFAULT_AUTO: &[Point] = &[(50, 0), (60, 40), (70, 70), (80, 100)];

/// Device facts. Defaults are guesses: no device Thimsy's Linux build supports today has a fan.
/// TODO(Phase 0): fill device.json's fan block for the first device with a fan (the PWM node, its pwm_enable values,
/// the lowest PWM that turns the fan, the CPU's thermal zone), and check that these curves keep it below its throttling
/// point.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Config {
    /// The PWM file, 0 to 255
    pub pwm: Vec<u8>,
    /// `pwm<N>_enable`; None when the driver has none
    pub enable: Option<Vec<u8>>,
    /// The value that gives the session the PWM
    pub manual_enable: i64,
    /// The value that gives it back to the kernel
    pub auto_enable: Option<i64>,
    /// The lowest PWM that turns the fan (a percent above 0 starts here)
    pub min: i64,
    pub max: i64,
    /// A temperature file in millidegrees C; empty when none is known
    pub sensor: Vec<u8>,
    /// device.json's curves for the two modes that take one
    pub cool: Option<Vec<Point>>,
    pub auto: Option<Vec<Point>>,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            pwm: Vec::new(),
            enable: None,
            manual_enable: 1,
            auto_enable: None,
            min: 0,
            max: 255,
            sensor: Vec::new(),
            cool: None,
            auto: None,
        }
    }
}

fn is_sys_path(path: &[u8]) -> bool {
    path.starts_with(b"/sys/")
}

/// The entry of `dir` whose `file` reads `want` (a hwmon's name, a thermal zone's type).
fn find_by_name(sysfs: &Sysfs, dir: &str, file: &str, want: &[u8]) -> Option<Vec<u8>> {
    let entries = sysfs.list(dir).into_iter();
    entries
        .map(|name| text([dir.as_bytes(), b"/", &name]))
        .find(|entry| {
            let line = sysfs.read_line(text([entry, b"/", file.as_bytes()]));
            line.as_deref() == Some(want)
        })
}

/// [[temp_c, percent], ...], temperatures rising, percents 0 to 100. None for anything else.
fn parse_curve(curve: &Value) -> Option<Vec<Point>> {
    let point = |entry: &Value| {
        let [temperature, percent] = entry.elements() else {
            return None;
        };
        let (t, p) = (temperature.as_int()?, percent.as_int()?);
        ((0..=150).contains(&t) && (0..=100).contains(&p)).then_some((t, p))
    };
    let points: Vec<Point> = curve
        .elements()
        .iter()
        .map(point)
        .collect::<Option<_>>()?;
    let rises = points.is_sorted_by(|a, b| a.0 < b.0);
    (rises && !points.is_empty()).then_some(points)
}

/// The block as device.json gives it, or why the device has no usable fan. `sysfs` finds the hwmon and the thermal zone
/// by name ("hwmon", "thermal_zone"); "pwm" and "sensor" may be absolute paths instead. With no sensor the top-level
/// thermal.sensor (the importer's) is used.
pub fn parse_config(device: &Value, sysfs: &Sysfs) -> Result<Config, String> {
    let f = &device["fan"];
    if !matches!(f, Value::Object(_)) {
        return Err("device.json has no fan block".into());
    }
    let word = |name: &str| f[name].as_bytes().unwrap_or_default();
    let number = |name: &str, least: i64, most: i64| Some(f[name].as_int()?.clamp(least, most));

    let hwmon = word("hwmon");
    let pwm = if hwmon.is_empty() {
        word("pwm").to_vec()
    } else {
        let base = find_by_name(sysfs, "/sys/class/hwmon", "name", hwmon)
            .ok_or_else(|| format!("no hwmon named {}", show(hwmon)))?;
        let name = f["pwm"].as_bytes().unwrap_or(b"pwm1");
        if is_sys_path(name) {
            name.to_vec()
        } else {
            text([&base, b"/", name])
        }
    };
    if pwm.is_empty() {
        return Err("the fan's PWM is not named".into());
    }
    if !is_sys_path(&pwm) || !sysfs.exists(&pwm) {
        return Err(format!("the fan's PWM {} is not there", show(&pwm)));
    }
    let beside = text([&pwm, b"_enable"]);
    let enable = match word("pwm_enable") {
        b"" => sysfs.exists(&beside).then_some(beside),
        path if is_sys_path(path) => Some(path.to_vec()),
        name => {
            let folder = pwm.iter().rposition(|c| *c == b'/').map_or(0, |at| at + 1);
            Some(text([&pwm[..folder], name]))
        }
    };
    let max = number("max", 1, 255).unwrap_or(255);
    let zone = Some(word("thermal_zone")).filter(|zone| !zone.is_empty());
    let zone = zone.and_then(|zone| find_by_name(sysfs, "/sys/class/thermal", "type", zone));
    let importers = device["thermal"]["sensor"].as_bytes().unwrap_or_default();
    let sensor = match (zone, word("sensor")) {
        (Some(zone), _) => text([&zone, b"/temp"]),
        (None, b"") => importers.to_vec(),
        (None, sensor) => sensor.to_vec(),
    };
    Ok(Config {
        pwm,
        enable,
        manual_enable: number("manual_enable", 0, 9).unwrap_or(1),
        auto_enable: number("auto_enable", 0, 9),
        min: number("min", 0, 255).unwrap_or(0).min(max),
        max,
        sensor,
        // A malformed curve is left out; the built-in one for the mode stands in.
        cool: parse_curve(&f["curves"]["cool"]),
        auto: parse_curve(&f["curves"]["auto"]),
    })
}

/// The PWM for a percent of the range (0 is off).
pub fn pwm_for_percent(c: &Config, percent: i64) -> i64 {
    match percent {
        ..=0 => 0,
        100.. => c.max,
        _ => c.min + ((c.max - c.min) * percent + 50) / 100,
    }
}

/// The curve's percent at a temperature (millidegrees): linear between points, the first point's below it, the last's
/// above it.
pub fn percent_at(curve: &[Point], milli_c: i64) -> i64 {
    // The first point at or above it, and the one before
    let above = curve.iter().position(|(t, _)| milli_c <= t * 1000);
    match above {
        None => curve.last().map_or(100, |(_, percent)| *percent),
        Some(0) => curve[0].1,
        Some(at) => {
            let (a, b) = (curve[at - 1], curve[at]);
            a.1 + (b.1 - a.1) * (milli_c - a.0 * 1000) / ((b.0 - a.0) * 1000)
        }
    }
}

/// The PWM the loop sets: the curve's at `milli_c`, except that a fall below `last` waits until the temperature is 3 °C
/// lower. `last`: None when nothing was set yet.
pub fn loop_pwm(c: &Config, curve: &[Point], milli_c: i64, last: Option<i64>) -> i64 {
    let at = |milli_c| pwm_for_percent(c, percent_at(curve, milli_c));
    let now = at(milli_c);
    match last {
        // Falling: only as far as the curve 3 °C higher allows, so the fan does not hunt.
        Some(last) if now < last => last.min(at(milli_c + HYSTERESIS_MILLI_C)),
        _ => now,
    }
}

const TIMER_LOOP: i32 = 1;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Mode {
    Off,
    Max,
    Cool,
    Auto,
}

impl Mode {
    fn of(value: &[u8]) -> Self {
        match value {
            b"off" => Self::Off,
            b"max" => Self::Max,
            b"cool" => Self::Cool,
            _ => Self::Auto,
        }
    }

    fn name(self) -> &'static str {
        match self {
            Self::Off => "off",
            Self::Max => "max",
            Self::Cool => "cool",
            Self::Auto => "auto",
        }
    }
}

/// None on a device without a fan: nothing to do there, and Fan Speed is hidden (Cap::Fan).
struct Fan(Option<Driver>);

struct Driver {
    config: Config,
    mode: Mode,
    /// Of the mode that the log told last
    told: Option<Mode>,
    /// What the loop goes by
    curve: Vec<Point>,
    /// The session has the PWM.
    manual: bool,
    sensor_failed: bool,
    /// The PWM written since the mode was set
    last: Option<i64>,
}

fn write(ctx: &Context, path: &[u8], value: i64) -> bool {
    let written = ctx.sysfs().write(path, value.to_string());
    if let Err(why) = &written {
        ctx.log(format!("cannot write {}: {why}", show(path)));
    }
    written.is_ok()
}

impl Driver {
    fn apply(&mut self, ctx: &Context) {
        ctx.cancel_timer(TIMER_LOOP);
        // A new mode writes its value once, whatever the PWM held.
        self.last = None;
        if self.told != Some(self.mode) {
            ctx.log(format!("Fan Speed {}", self.mode.name()));
            self.told = Some(self.mode);
        }
        let (own, built_in) = match self.mode {
            Mode::Off | Mode::Max => {
                self.take(ctx);
                let pwm = if self.mode == Mode::Off {
                    0
                } else {
                    self.config.max
                };
                self.set(ctx, pwm);
                return;
            }
            Mode::Cool => (&self.config.cool, DEFAULT_COOL),
            Mode::Auto => (&self.config.auto, DEFAULT_AUTO),
        };
        if self.mode == Mode::Auto
            && own.is_none()
            && let (Some(value), Some(enable)) = (self.config.auto_enable, &self.config.enable)
        {
            // The kernel's own control (its thermal zone's trip points drive the fan).
            write(ctx, enable, value);
            self.manual = false;
            return;
        }
        self.curve = own.clone().unwrap_or_else(|| built_in.to_vec());
        self.take(ctx);
        self.follow(ctx);
    }

    /// One turn of the loop.
    fn follow(&mut self, ctx: &Context) {
        let sensor = &self.config.sensor;
        let line = Some(sensor).filter(|path| !path.is_empty());
        let line = line.and_then(|path| ctx.sysfs().read_line(path));
        let pwm = match line.and_then(|line| parse_int(&line)) {
            Some(milli_c) => {
                self.sensor_failed = false;
                loop_pwm(&self.config, &self.curve, milli_c, self.last)
            }
            None => {
                if !self.sensor_failed {
                    let sensor = show(sensor);
                    ctx.log(format!(
                        "cannot read the temperature ({sensor}): the fan runs at max"
                    ));
                }
                self.sensor_failed = true;
                self.config.max
            }
        };
        self.set(ctx, pwm);
        ctx.set_timer_in(TIMER_LOOP, INTERVAL);
    }

    fn take(&mut self, ctx: &Context) {
        if let Some(enable) = &self.config.enable {
            self.manual = self.manual || write(ctx, enable, self.config.manual_enable);
        }
    }

    fn set(&mut self, ctx: &Context, pwm: i64) {
        if self.last != Some(pwm) && write(ctx, &self.config.pwm, pwm) {
            self.last = Some(pwm);
        }
    }
}

impl Module for Fan {
    fn name(&self) -> &'static str {
        "Fan"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.watch(MODE_KEY).sleep_step(
            SleepPhase::PostWake,
            rank::WAKE_FAMILY_HOOK + 20,
            "fan",
        );
    }

    fn start(&mut self, ctx: &Context) -> bool {
        let config = match parse_config(ctx.device(), ctx.sysfs()) {
            Ok(config) => config,
            Err(why) => {
                ctx.log(format!("no fan to drive: {why}"));
                return true;
            }
        };
        if config.sensor.is_empty() {
            ctx.log("the fan block names no temperature: cool runs the fan at max");
        }
        let mode = ctx.value(MODE_KEY);
        let driver = self.0.insert(Driver {
            config,
            mode: Mode::of(&mode),
            told: None,
            curve: Vec::new(),
            manual: false,
            sensor_failed: false,
            last: None,
        });
        driver.apply(ctx);
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, value: &[u8]) {
        if let Some(driver) = &mut self.0 {
            driver.mode = Mode::of(value);
            driver.apply(ctx);
        }
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        if let Some(driver) = &mut self.0 {
            driver.follow(ctx);
        }
    }

    fn on_sleep_step(&mut self, ctx: &Context, _phase: SleepPhase, _id: &str) {
        if let Some(driver) = &mut self.0 {
            // Written again: the driver may have lost its state in the suspend.
            driver.manual = false;
            driver.apply(ctx);
        }
    }
}
