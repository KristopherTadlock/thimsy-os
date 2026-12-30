// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Accel: the IIO accelerometer reader behind Display > Screen Orientation's Auto (IIO-ACCEL; DECISIONS.md
//! CU-IIO-ACCEL-1, amending CU-W40-D4-2). A device whose device.json has a sensors.accel block
//! (linux/schema/device.d/sensors.schema.json; thimsy-prop derives ro.thimsy.device.accelerometer from it) gets:
//!
//!   sys.thimsy.accel.present  "1" while the declared IIO device is there and a sample reads, else "0". With the device
//!                             flag it is Nano's Cap::Accelerometer, so Auto is offered only where this reader can turn
//!                             the home.
//!   sys.thimsy.accel.turn     the home's turn in degrees (0, 90, 180, 270, in the Screen Orientation row's sense:
//!                             Landscape 0, Portrait (reverse) 90, Landscape (reverse) 180, Portrait 270), from the
//!                             last stable reading; empty until one reads. Nano's Linux Display turns the home by it at
//!                             each start while the row is Auto.
//!
//! While the row is Auto the module polls the sensor ([`POLL`], as Jack polls its switch) and, when the stable turn no
//! longer matches the turn Nano's home shows (sys.thimsy.display.home_turn, which the Display publishes) on the panel
//! with no game running and the device awake, asks the session for restart-nano: the home's size is fixed when Nano
//! starts (CU-W40-D4-2), so a new turn is a new Nano, as a fixed choice's change is. At any other row it does not poll:
//! one sample at start seeds the turn, so choosing Auto (or Nano's next start) already knows it.
//!
//! The sensor is found by name under /sys/bus/iio/devices, never by its number (S04board's find_iio rule), and read
//! through in_accel_{x,y,z}_raw with in_accel_scale (or a per-axis in_accel_<axis>_scale) and in_accel_<axis>_offset,
//! the IIO ABI's processed value (raw + offset) * scale in m/s^2. device.json's mount_matrix maps the sensor's axes to
//! the device's: x right and y up in the natural (landscape) pose, z out of the screen, where a resting accelerometer
//! reads the world's up (landscape upright: +y; turned a quarter clockwise into portrait: -x). No device Thimsy's Linux
//! build supports today declares one, so the matrix's identity default is a guess.
//! TODO(Phase 0): on the first device with an accelerometer, fill sensors.accel (the IIO name and the mount matrix),
//! and check each pose's turn against Android's Auto on the same unit.

use thimsy_base::json::Value;
use thimsy_base::uevent::Uevent;
use thimsy_base::{show, until_nul};

use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module, SleepPhase};
use crate::io::sysfs::{Sysfs, parse_int, text};

pub fn make() -> Box<dyn Module> {
    Box::new(Accel::default())
}

pub const ORIENTATION_KEY: &str = "persist.gammaos.nano.orientation";
pub const PRESENT_KEY: &str = "sys.thimsy.accel.present";
pub const TURN_KEY: &str = "sys.thimsy.accel.turn";
/// Nano's Display
pub const SHOWN_KEY: &str = "sys.thimsy.display.shown";
/// Nano's Display
pub const HOME_TURN_KEY: &str = "sys.thimsy.display.home_turn";
/// The session
pub const POWER_STATE_KEY: &str = "sys.thimsy.power.state";
/// While the row is Auto (Jack's rate for a switch)
pub const POLL: Ms = 500;
/// For a declared sensor that has not probed yet
pub const REDISCOVER: Ms = 5000;
pub const RESTART_COOLDOWN: Ms = 5000;
/// Consecutive readings of a new turn before it stands
pub const STABLE_READS: u32 = 3;

type Matrix = [[f64; 3]; 3];

#[derive(Clone, Debug, PartialEq)]
pub struct Config {
    /// The IIO device's name; None takes the first with accel channels.
    pub name: Option<Vec<u8>>,
    /// The sensor's axes to the device's
    pub mount: Matrix,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            name: None,
            mount: [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]],
        }
    }
}

/// A signed permutation: each row and column one entry of 1 or -1, the rest 0. Any other matrix would bend gravity into
/// a turn the device is not in.
fn parse_mount(matrix: &Value) -> Result<Matrix, &'static str> {
    const NUMBERS: &str = "sensors.accel.mount_matrix is not 9 numbers";
    if matrix.elements().len() != 9 {
        return Err(NUMBERS);
    }
    let mut mount = Matrix::default();
    for (entry, to) in matrix.elements().iter().zip(mount.as_flattened_mut()) {
        *to = entry.as_f64().ok_or(NUMBERS)?;
        if ![-1.0, 0.0, 1.0].contains(to) {
            return Err("sensors.accel.mount_matrix entries are -1, 0 or 1");
        }
    }
    let one = |line: [f64; 3]| line.iter().filter(|entry| **entry != 0.0).count() == 1;
    let column = |k: usize| mount.map(|row| row[k]);
    if !(0..3).all(|k| one(mount[k]) && one(column(k))) {
        return Err("sensors.accel.mount_matrix does not permute the axes");
    }
    Ok(mount)
}

/// device.json's sensors.accel block, or why there is none to go by.
pub fn parse_config(device: &Value) -> Result<Config, &'static str> {
    let a = &device["sensors"]["accel"];
    if !matches!(a, Value::Object(_)) {
        return Err("device.json has no sensors.accel block");
    }
    let mut config = Config::default();
    if !a["name"].is_null() {
        // An IIO name as the schema spells it: anything else (a path, a space) matches no device's name file and would
        // only leave Auto hidden with no reason in the log beyond "not there yet".
        let legal = |c: &u8| c.is_ascii_alphanumeric() || b"_.-".contains(c);
        let name = a["name"].as_bytes();
        let name = name.filter(|name| !name.is_empty() && name.iter().all(legal));
        let name = name.ok_or("sensors.accel.name is not an IIO device name")?;
        config.name = Some(name.to_vec());
    }
    if !a["mount_matrix"].is_null() {
        config.mount = parse_mount(&a["mount_matrix"])?;
    }
    Ok(config)
}

/// The IIO device's folder ("/sys/bus/iio/devices/iio:deviceN"): the name, when one is given, and in_accel_{x,y,z}_raw
/// all there.
pub fn find_device(sysfs: &Sysfs, config: &Config) -> Option<Vec<u8>> {
    const BASE: &str = "/sys/bus/iio/devices";
    let is_it = |dir: &Vec<u8>| {
        let name = || sysfs.read_line(text([dir, b"/name"]));
        let named = config.name.is_none() || name() == config.name;
        let raw = |axis| text([dir, b"/in_accel_", axis, b"_raw"]);
        named && AXES.iter().all(|axis| sysfs.exists(raw(axis)))
    };
    // Triggers share the folder.
    let devices = sysfs.list(BASE).into_iter();
    devices
        .filter(|name| name.starts_with(b"iio:device"))
        .map(|name| text([BASE.as_bytes(), b"/", &name]))
        .find(is_it)
}

const AXES: [&[u8]; 3] = [b"x", b"y", b"z"];

/// One reading in the device's frame (the mount matrix applied).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Sample {
    pub x: f64,
    pub y: f64,
    pub z: f64,
    /// Every axis had a scale file (shared or per-axis), so the value is in m/s^2 and its magnitude means something;
    /// with no scale file at all the raw counts' ratios are all that is known.
    pub scaled: bool,
}

/// A file's number: None when it is there and is no number (a driver writing something else is not a scale of 1),
/// Some(None) when it is not there.
fn number(sysfs: &Sysfs, path: Vec<u8>) -> Option<Option<f64>> {
    let Some(line) = sysfs.read_line(path) else {
        return Some(None);
    };
    let line = until_nul(&line);
    let start = line
        .iter()
        .position(|c| !matches!(c, b' ' | b'\t'..=b'\r'))?;
    let value: f64 = std::str::from_utf8(&line[start..]).ok()?.parse().ok()?;
    value.is_finite().then_some(Some(value))
}

/// As [`number`], for a scale: a positive factor (the mount matrix carries the signs). Zero or a negative one would
/// leave present reading 1 over a sensor that can never turn the home, or turn it the wrong way.
fn scale(sysfs: &Sysfs, path: Vec<u8>) -> Option<Option<f64>> {
    number(sysfs, path).filter(|scale| scale.is_none_or(|scale| scale > 0.0))
}

/// Reads the in_accel_* channels under `dir`. None when a raw channel cannot be read or parsed, a scale or offset file
/// that is there does not parse, a scale is not a positive factor, or only some axes have a scale file (mixed units).
pub fn read_sample(sysfs: &Sysfs, dir: &[u8], config: &Config) -> Option<Sample> {
    let shared = scale(sysfs, text([dir, b"/in_accel_scale"]))?;
    let mut sensor = [0.0; 3];
    let mut scaled = 0;
    for (axis, value) in AXES.into_iter().zip(&mut sensor) {
        let file = |what| text([dir, b"/in_accel_", axis, what]);
        let raw = parse_int(&sysfs.read_line(file(b"_raw"))?)?;
        let scale = scale(sysfs, file(b"_scale"))?.or(shared);
        let offset = number(sysfs, file(b"_offset"))?;
        scaled += u32::from(scale.is_some());
        *value = (raw as f64 + offset.unwrap_or(0.0)) * scale.unwrap_or(1.0);
        if !value.is_finite() {
            return None;
        }
    }
    // Mixed units: some axes in m/s^2, others in raw counts. Neither the magnitude nor the ratios mean anything then
    // (x_scale 0.0096 alone reads Portrait's x as -9.8 beside a raw y of 15, and the turn comes out Landscape), so the
    // reading is refused, as a zero or negative scale is: present stays 0 and Auto hidden rather than wrong.
    if ![0, 3].contains(&scaled) {
        return None;
    }
    let [x, y, z] = config
        .mount
        .map(|row| row[0] * sensor[0] + row[1] * sensor[1] + row[2] * sensor[2]);
    Some(Sample {
        x,
        y,
        z,
        scaled: scaled == 3,
    })
}

/// The home's turn for a reading, or None for no decision: the device too flat (the in-plane part under half the
/// whole), a scaled magnitude far from gravity (the device is being shaken, or the scale is not m/s^2), or the reading
/// near a diagonal, where a turn other than `current` must win by half again to take over, so the home does not hunt
/// between two turns at 45 degrees.
pub fn turn_for(s: &Sample, current: Option<i32>) -> Option<i32> {
    let total = (s.x * s.x + s.y * s.y + s.z * s.z).sqrt();
    // A scaled reading at rest is gravity, 9.81 m/s^2; far from it the device is moving (or the scale is not the IIO
    // ABI's), and its direction is not the pose's.
    if total <= 0.0 || total.is_nan() || s.scaled && !(4.9..=14.7).contains(&total) {
        return None;
    }
    if (s.x * s.x + s.y * s.y).sqrt() < 0.5 * total {
        return None; // too flat: the last turn stands
    }
    // The world's up in the device's frame: +y landscape, +x a quarter turn anticlockwise (Portrait (reverse)), -y
    // upside down, -x clockwise (Portrait).
    let (x, y) = (s.x.abs(), s.y.abs());
    let (turn, dominant, other) = if y >= x {
        (if s.y >= 0.0 { 0 } else { 180 }, y, x)
    } else {
        (if s.x >= 0.0 { 90 } else { 270 }, x, y)
    };
    let near_a_diagonal = dominant < 1.5 * other;
    (Some(turn) == current || !near_a_diagonal).then_some(turn)
}

/// A turn from a key's text.
pub fn parse_turn(text: &[u8]) -> Option<i32> {
    match text {
        b"0" => Some(0),
        b"90" => Some(90),
        b"180" => Some(180),
        b"270" => Some(270),
        _ => None,
    }
}

/// Consecutive readings of one new turn before it becomes the stable turn. A reading with no decision breaks the run
/// and keeps the stable turn: flat on a table, the home stays as it was.
#[derive(Debug, Default)]
pub struct StableTurn {
    stable: Option<i32>,
    /// A new turn and how often it was read in a row
    run: Option<(i32, u32)>,
}

impl StableTurn {
    pub fn stable(&self) -> Option<i32> {
        self.stable
    }

    /// Takes a first reading at once (the module's start, before Nano).
    pub fn seed(&mut self, turn: Option<i32>) {
        self.stable = turn.or(self.stable);
        self.run = None;
    }

    /// True when this reading made a new turn stable.
    pub fn feed(&mut self, turn: Option<i32>) -> bool {
        let Some(turn) = turn.filter(|_| turn != self.stable) else {
            self.run = None;
            return false;
        };
        let before = self.run.filter(|(candidate, _)| *candidate == turn);
        let reads = before.map_or(0, |(_, reads)| reads) + 1;
        if reads < STABLE_READS {
            self.run = Some((turn, reads));
            return false;
        }
        self.seed(Some(turn));
        true
    }
}

const TIMER_POLL: i32 = 1;

#[derive(Default)]
struct Accel {
    /// None on a device that declares no accelerometer: nothing to do there, and Auto is hidden (Cap::Accelerometer).
    config: Option<Config>,
    present: bool,
    /// The IIO device's folder, while it is there and reads
    dir: Option<Vec<u8>>,
    /// The row is Auto.
    auto: bool,
    turn: StableTurn,
    failures: u32,
    last_restart: Option<Ms>,
}

fn publish_turn(ctx: &Context, turn: Option<i32>) {
    if let Some(turn) = turn {
        ctx.set(TURN_KEY, turn.to_string());
    }
}

impl Accel {
    fn sample(&self, ctx: &Context) -> Option<Sample> {
        read_sample(ctx.sysfs(), self.dir.as_deref()?, self.config.as_ref()?)
    }

    fn lost(&mut self, ctx: &Context) {
        self.dir = None;
        self.failures = 0;
        self.present = false;
        ctx.set(PRESENT_KEY, "0");
        ctx.set(TURN_KEY, "");
    }

    /// Finds the sensor and seeds the turn from one reading. When it is not there (yet), or the reading fails, present
    /// reads "0", so Auto stays hidden until the reader can turn the home.
    fn discover(&mut self, ctx: &Context, first: bool) {
        let Some(config) = &self.config else { return };
        self.dir = find_device(ctx.sysfs(), config);
        let (Some(dir), Some(sample)) = (&self.dir, self.sample(ctx)) else {
            if first || self.present {
                ctx.log(match (&self.dir, &config.name) {
                    (Some(dir), _) => format!("cannot read {}: Auto stays hidden", show(dir)),
                    (None, None) => "no IIO accelerometer yet: Auto stays hidden".into(),
                    (None, Some(name)) => format!(
                        "no IIO accelerometer named {} yet: Auto stays hidden",
                        show(name)
                    ),
                });
            }
            self.lost(ctx);
            return;
        };
        if !self.present {
            ctx.log(format!("the accelerometer is {}", show(dir)));
        }
        self.failures = 0;
        self.present = true;
        ctx.set(PRESENT_KEY, "1");
        self.turn.seed(turn_for(&sample, self.turn.stable()));
        publish_turn(ctx, self.turn.stable());
    }

    fn poll(&mut self, ctx: &Context) {
        let Some(sample) = self.sample(ctx) else {
            self.failures += 1;
            if self.failures >= STABLE_READS {
                let dir = show(self.dir.as_deref().unwrap_or_default());
                ctx.log(format!(
                    "cannot read {dir}: looking for the accelerometer again"
                ));
                self.lost(ctx);
            }
            return;
        };
        self.failures = 0;
        let stable = self.turn.stable();
        if self.turn.feed(turn_for(&sample, stable))
            && let Some(turn) = self.turn.stable()
        {
            publish_turn(ctx, Some(turn));
            ctx.log(format!("the home's Auto turn is {turn} degrees"));
        }
        self.maybe_restart(ctx);
    }

    /// The home shows another turn than Auto's, on the panel, awake, with no game: a new Nano turns it. The cooldown
    /// keeps a Nano that does not come back (or a home_turn nobody updates) from being restarted in a loop.
    fn maybe_restart(&mut self, ctx: &Context) {
        let value = |key| ctx.value(key);
        let Some(turn) = self.turn.stable() else {
            return;
        };
        if value(SHOWN_KEY) != b"panel" || value(POWER_STATE_KEY) == b"sleeping" {
            return;
        }
        if ctx.game_pgid() != 0 || !ctx.nano_running() {
            return;
        }
        if parse_turn(&value(HOME_TURN_KEY)).is_none_or(|shown| shown == turn) {
            return;
        }
        let now = ctx.now();
        if self
            .last_restart
            .is_some_and(|last| now - last < RESTART_COOLDOWN)
        {
            return;
        }
        self.last_restart = Some(now);
        ctx.log(format!(
            "Screen Orientation Auto turns the home {turn} degrees; starting Nano again"
        ));
        ctx.request("restart-nano");
    }

    fn schedule(&self, ctx: &Context) {
        ctx.cancel_timer(TIMER_POLL);
        if self.dir.is_none() {
            ctx.set_timer_in(TIMER_POLL, REDISCOVER);
        } else if self.auto {
            ctx.set_timer_in(TIMER_POLL, POLL);
        }
    }
}

impl Module for Accel {
    fn name(&self) -> &'static str {
        "Accel"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .watch(ORIENTATION_KEY)
            .watch(SHOWN_KEY)
            .watch(POWER_STATE_KEY)
            .uevents("iio")
            .sleep_step(SleepPhase::PostWake, 850, "accel");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        match parse_config(ctx.device()) {
            Err(why) => {
                ctx.log(format!("no accelerometer to read: {why}"));
                self.lost(ctx);
            }
            Ok(config) => {
                self.config = Some(config);
                self.auto = ctx.value(ORIENTATION_KEY) == b"auto";
                self.discover(ctx, true);
                self.schedule(ctx);
            }
        }
        true
    }

    /// The panel shown again, or the device awake again, needs nothing here: the poll's next reading asks for the
    /// restart, once Nano's Display has published the turn it shows. So a take-back that already turns the home is not
    /// raced.
    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        if self.config.is_none() || key != ORIENTATION_KEY {
            return;
        }
        self.auto = value == b"auto";
        if self.auto && self.dir.is_some() {
            self.poll(ctx);
        }
        self.schedule(ctx); // Auto starts the poll; a fixed row stops it
    }

    /// A sensor that probes late, and one that goes away or is replaced under a fixed row (where nothing polls, so
    /// present would otherwise stay 1 over a sensor that is gone). The same device still there is nothing: no re-seed
    /// past the stability run for a uevent that changed nothing.
    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        let Some(config) = &self.config else { return };
        if find_device(ctx.sysfs(), config) != self.dir {
            self.discover(ctx, false);
            self.schedule(ctx);
        }
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        if self.dir.is_none() {
            self.discover(ctx, false);
        } else if self.auto {
            self.poll(ctx);
        }
        self.schedule(ctx);
    }

    /// The device may have turned while it slept. The poll (Auto) reads it again once the wake's steps are done; a
    /// fixed row needs nothing.
    fn on_sleep_step(&mut self, ctx: &Context, _phase: SleepPhase, _id: &str) {
        if self.config.is_some() {
            self.schedule(ctx);
        }
    }
}
