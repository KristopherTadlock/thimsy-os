// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Leds module (RGB-LED; FEATURE-GAPS S-30a; DECISIONS.md CU-RGB-LED; linux/docs/session.md, "LEDs"): the RGB stick
//! LEDs, the work Android's GammaRGB daemon (gammargb, started by the vendor's init.gammargb.rc) does in Nano mode. It
//! reads the rgb.* settings Nano's RGB rows write (core/led_effects.rs has the keys and what each LED shows) and drives
//! the LEDs device.json's leds block names (linux/schema/device.d/leds.schema.json):
//!
//! ```text
//! multicolor  the kernel's multicolor LED class: one /sys/class/leds/<name> per LED, its multi_intensity in
//!             multi_index's order and its brightness;
//! rgb-nodes   three single-colour LED class nodes per LED (red, green, blue), each a brightness;
//! serial      an LED controller on a UART (the H700 devices' stick-LED MCU): one frame per change, laid out by the
//!             block (header, each LED's bytes in color_order, a checksum, trailer);
//! pending     a device the importer knows has stick LEDs (ROCKNIX's quirk) whose control facts wait for Phase 0
//!             (TODO.md, RGB-LED): the module does not start.
//! ```
//!
//! A "power" LED class node, when the block names one, is turned on while any LED is lit and off when all are dark (the
//! H700 devices' MCU supply, a GPIO LED in their device trees).
//!
//! Nothing runs per frame: the module writes the LEDs when a key it watches changes, and sets a timer (TICK_MS, or
//! fade_step for a fade) only while an effect runs, a colour fades or the Start+Select flash plays. In Follow Screen
//! with Fade on, each sample fades over one sample period, so the timer runs while the samples keep changing
//! (CU-RGB-LED-6). A device without an RGB block leaves the module out (start returns false).
//!
//! The LEDs go dark while sys.thimsy.power.state is "sleeping" (the screen off: a sleep or a doze), and in a sleep step
//! before the suspend (the key's change would come too late); a step after the wake lights them again, but not after a
//! wake kept dark (Services::keep_screen_off): the screen is still off and the device sleeps again. They go dark when
//! the session stops.
//!
//! Effects 1-5 are offered on every device with LEDs (Chase and Rainbow Wave need two LEDs or more): at start the
//! module writes persist.gammaos.rgb.effect<N>.supported, which Nano's Effect chooser reads, when the stored value
//! differs.
//!
//! Verb: "leds:flash" plays the flash now (whatever Start+Select LED says), "leds:refresh" reads the settings again and
//! writes the LEDs. Both answer "ok"; anything else is an error.

use std::collections::BTreeSet;
use std::fs::{File, OpenOptions};
use std::io::{IsTerminal, Write};
use std::os::fd::AsRawFd;
use std::os::unix::fs::OpenOptionsExt;

use thimsy_base::json::Value;
use thimsy_base::show;
use thimsy_base::sys::{self as base, EAGAIN, EINTR};

use crate::core::Ms;
use crate::core::led_effects::*;
use crate::core::module::{
    Answer, Context, Declarations, Module, Request, SleepPhase, ok, rank, refuse,
};
use crate::io::sys::{Baud, raw_uart};
use crate::io::sysfs::parse_int;

const TICK: i32 = 1;
/// A zone's LED count in a serial block, as the schema allows.
const MAX_ZONE_LEDS: i64 = 64;
/// An LED class node's max_brightness when it cannot be read.
const DEFAULT_MAX: i32 = 255;

pub fn make() -> Box<dyn Module> {
    Box::new(Leds::default())
}

// ---- device.json ----------------------------------------------------------------------------------------------------

/// device.json's leds block, as the module drives it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LedDevice {
    pub backend: Backend,
    /// An LED class directory
    pub power: Option<String>,
    /// serial: each LED's bytes; multicolor: without multi_index. The channels (0 red, 1 green, 2 blue).
    pub color_order: [usize; 3],
    pub layout: Layout,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Backend {
    /// One LED class directory per LED, in the frame's order
    Multicolor(Vec<String>),
    /// One for red, green and blue per LED, in the frame's order
    RgbNodes(Vec<[String; 3]>),
    Serial(Serial),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Serial {
    /// /dev/ttyS5
    pub device: String,
    pub baud: Baud,
    pub header: Vec<u8>,
    pub trailer: Vec<u8>,
    pub checksum: Checksum,
    /// The first byte the checksum covers (0: the header's first)
    pub checksum_from: usize,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Checksum {
    None,
    /// The bytes' sum, its low 8 bits
    Sum8,
    Xor8,
}

/// A path under `folder` that does not leave it.
fn path_in(folder: &str, value: &Value) -> Option<String> {
    let path = show(value.as_bytes()?).into_owned();
    (path.starts_with(folder) && !path.contains("..")).then_some(path)
}

fn sys_path(value: &Value) -> Option<String> {
    path_in("/sys/", value)
}

fn bytes_of(value: &Value) -> Option<Vec<u8>> {
    match value {
        Value::Null => Some(Vec::new()),
        Value::Array(bytes) => bytes
            .iter()
            .map(|b| u8::try_from(b.as_int()?).ok())
            .collect(),
        _ => None,
    }
}

/// color_order ("rgb", "grb", ...) as channels; None when it is not a permutation of rgb.
pub fn channel_order(color_order: &[u8]) -> Option<[usize; 3]> {
    let order: [u8; 3] = color_order.try_into().ok()?;
    let channel = |c: u8| b"rgb".iter().position(|known| *known == c);
    let [a, b, c] = order.map(channel);
    let (a, b, c) = (a?, b?, c?);
    (a != b && b != c && a != c).then_some([a, b, c])
}

/// A multicolor LED's multi_index ("red green blue"): the channel of each of its intensities, None for a colour the
/// LEDs' RGB does not drive (left at 0).
pub fn parse_multi_index(text: &[u8]) -> Vec<Option<usize>> {
    let words = text.split(|c| matches!(c, b' ' | b'\t' | b'\n' | b'\r'));
    let words = words.filter(|word| !word.is_empty());
    let channel = |word: &[u8]| match word {
        b"red" => Some(0),
        b"green" => Some(1),
        b"blue" => Some(2),
        _ => None,
    };
    words.map(channel).collect()
}

/// Reads device.json's "leds" value. An error says why there is nothing the module can drive: no block, the importer's
/// list of plain LED class nodes, a pending block, or a malformed one.
pub fn parse_led_device(block: &Value) -> Result<LedDevice, String> {
    match block {
        Value::Null => return Err("device.json has no leds block".into()),
        Value::Array(_) => {
            return Err("device.json's leds lists plain LEDs, not an RGB block".into());
        }
        Value::Object(_) => {}
        _ => return Err("device.json's leds is not an object".into()),
    }
    let kind = block["backend"].as_bytes().unwrap_or_default();
    match kind {
        b"multicolor" | b"rgb-nodes" | b"serial" => {}
        b"pending" => {
            return Err(
                "the leds block is pending: its control facts wait for Phase 0 (TODO.md, RGB-LED)"
                    .into(),
            );
        }
        _ => {
            return Err(format!(
                "leds.backend '{}' is not multicolor, rgb-nodes, serial or pending",
                show(kind)
            ));
        }
    }
    let power = match &block["power"] {
        Value::Null => None,
        path => Some(sys_path(path).ok_or("leds.power is not a /sys path")?),
    };
    let color_order = match &block["color_order"] {
        Value::Null => [0, 1, 2],
        order => channel_order(order.as_bytes().unwrap_or_default())
            .ok_or("leds.color_order is not an order of r, g and b")?,
    };
    let zones = block["zones"].elements();
    if !(1..=2).contains(&zones.len()) {
        return Err("leds.zones needs one or two zones".into());
    }
    let mut layout = Layout::default();
    let (mut nodes, mut rgb_nodes) = (Vec::new(), Vec::new());
    for zone in zones {
        let (name, side) = match zone["name"].as_bytes() {
            Some(b"all") => ("all", Zone::All),
            Some(b"left") => ("left", Zone::Left),
            Some(b"right") => ("right", Zone::Right),
            _ => return Err("a leds zone is not all, left or right".into()),
        };
        if layout.has(side) {
            return Err(format!("two leds zones named {name}"));
        }
        let count = match kind {
            b"multicolor" => {
                let list = zone["nodes"].elements();
                if list.is_empty() {
                    return Err(format!("leds zone {name} has no nodes"));
                }
                for node in list {
                    nodes.push(sys_path(node).ok_or("a leds node is not a /sys path")?);
                }
                list.len()
            }
            b"rgb-nodes" => {
                let list = zone["leds"].elements();
                if list.is_empty() {
                    return Err(format!("leds zone {name} has no leds"));
                }
                for led in list {
                    let paths = ["red", "green", "blue"].map(|colour| sys_path(&led[colour]));
                    let [Some(red), Some(green), Some(blue)] = paths else {
                        return Err("an rgb-nodes LED needs red, green and blue /sys paths".into());
                    };
                    rgb_nodes.push([red, green, blue]);
                }
                list.len()
            }
            _ => match zone["count"].as_int() {
                Some(count @ 1..=MAX_ZONE_LEDS) => count as usize,
                _ => {
                    return Err(format!(
                        "leds zone {name} needs a count of 1 to {MAX_ZONE_LEDS}"
                    ));
                }
            },
        };
        layout.0.push((side, count));
    }
    if layout.has(Zone::All) && zones.len() > 1 {
        return Err("a zone named all must be the only one".into());
    }
    Ok(LedDevice {
        backend: match kind {
            b"multicolor" => Backend::Multicolor(nodes),
            b"rgb-nodes" => Backend::RgbNodes(rgb_nodes),
            _ => Backend::Serial(parse_serial(&block["serial"])?),
        },
        power,
        color_order,
        layout,
    })
}

fn parse_serial(block: &Value) -> Result<Serial, &'static str> {
    if !matches!(block, Value::Object(_)) {
        return Err("a serial leds block needs its serial object");
    }
    let device = path_in("/dev/", &block["device"])
        .filter(|path| path != "/dev/")
        .ok_or("leds.serial.device is not a /dev path")?;
    let baud = block["baud"].as_int().and_then(Baud::new);
    let baud = baud.ok_or("leds.serial.baud is not a rate the UART takes")?;
    let (Some(header), Some(trailer)) = (bytes_of(&block["header"]), bytes_of(&block["trailer"]))
    else {
        return Err("leds.serial's header and trailer are lists of bytes");
    };
    let checksum = match &block["checksum"] {
        Value::Null => Checksum::None,
        name => match name.as_bytes() {
            Some(b"none") => Checksum::None,
            Some(b"sum8") => Checksum::Sum8,
            Some(b"xor8") => Checksum::Xor8,
            _ => return Err("leds.serial.checksum is not none, sum8 or xor8"),
        },
    };
    let checksum_from = match &block["checksum_from"] {
        Value::Null => 0,
        from => from
            .as_int()
            .and_then(|from| usize::try_from(from).ok())
            .filter(|from| *from <= header.len())
            .ok_or("leds.serial.checksum_from is not inside the header")?,
    };
    Ok(Serial {
        device,
        baud,
        header,
        trailer,
        checksum,
        checksum_from,
    })
}

/// The serial frame for one frame of colours (one per LED, in the frame's order).
pub fn encode_serial_frame(serial: &Serial, color_order: [usize; 3], frame: &[Rgb]) -> Vec<u8> {
    let mut out = serial.header.clone();
    out.extend(frame.iter().flat_map(|led| color_order.map(|c| led.0[c])));
    let covered = out.iter().skip(serial.checksum_from);
    match serial.checksum {
        Checksum::None => {}
        Checksum::Sum8 => out.push(covered.fold(0, |sum: u8, b| sum.wrapping_add(*b))),
        Checksum::Xor8 => out.push(covered.fold(0, |sum, b| sum ^ b)),
    }
    out.extend(&serial.trailer);
    out
}

// ---- The hardware ---------------------------------------------------------------------------------------------------

/// 0-255 onto 0-max, rounded.
fn onto(value: u8, max: i32) -> i32 {
    (i32::from(value) * max + 127) / 255
}

/// A node's max_brightness.
fn max_of(ctx: &Context, node: &str) -> i32 {
    let max = ctx.sysfs().read_line(format!("{node}/max_brightness"));
    let max = max.and_then(|text| parse_int(&text)).filter(|max| *max > 0);
    max.map_or(DEFAULT_MAX, |max| max.min(1 << 20) as i32)
}

/// A multicolor LED.
struct Node {
    path: String,
    max: i32,
    index: Vec<Option<usize>>,
    on: bool,
}

/// A single-colour LED.
struct ColourNode {
    path: String,
    max: i32,
}

enum Driver {
    Multicolor(Vec<Node>),
    RgbNodes(Vec<[ColourNode; 3]>),
    Serial {
        about: Serial,
        color_order: [usize; 3],
        port: Option<File>,
    },
}

/// Turned on while any LED is lit.
struct Power {
    path: String,
    max: i32,
    /// None: not known yet
    on: Option<bool>,
}

/// Files that could not be written, each logged once.
#[derive(Default)]
struct Failures(BTreeSet<String>);

impl Failures {
    fn note(&mut self, ctx: &Context, what: &str, why: &str) {
        if self.0.insert(what.to_owned()) {
            ctx.log(format!("cannot write {what}: {why}"));
        }
    }

    fn write(&mut self, ctx: &Context, path: &str, value: &str) {
        if let Err(why) = ctx.sysfs().write(path, value) {
            self.note(ctx, path, &why);
        }
    }
}

struct Hardware {
    driver: Driver,
    power: Option<Power>,
    /// What the LEDs were last given
    shown: Frame,
    /// `shown` is on the LEDs (false: write every LED next time)
    written: bool,
    failures: Failures,
}

impl Hardware {
    /// The nodes' max_brightness and multi_index are read once (device facts).
    fn new(ctx: &Context, device: LedDevice) -> Self {
        let node = |path: String| {
            let index = ctx.sysfs().read_line(format!("{path}/multi_index"));
            let index = index.map(|text| parse_multi_index(&text));
            let fallback = || device.color_order.map(Some).to_vec();
            Node {
                max: max_of(ctx, &path),
                index: index.filter(|i| !i.is_empty()).unwrap_or_else(fallback),
                path,
                on: false,
            }
        };
        let colour_node = |path: String| ColourNode {
            max: max_of(ctx, &path),
            path,
        };
        Self {
            power: device.power.map(|path| Power {
                max: max_of(ctx, &path),
                path,
                on: None,
            }),
            driver: match device.backend {
                Backend::Multicolor(nodes) => {
                    Driver::Multicolor(nodes.into_iter().map(node).collect())
                }
                Backend::RgbNodes(leds) => {
                    let leds = leds.into_iter().map(|led| led.map(colour_node));
                    Driver::RgbNodes(leds.collect())
                }
                Backend::Serial(about) => Driver::Serial {
                    about,
                    color_order: device.color_order,
                    port: None,
                },
            },
            shown: device.layout.blank(),
            written: false,
            failures: Failures::default(),
        }
    }

    fn name(&self) -> String {
        match &self.driver {
            Driver::Multicolor(_) => "multicolor".into(),
            Driver::RgbNodes(_) => "rgb-nodes".into(),
            Driver::Serial { about, .. } => format!("serial {}", about.device),
        }
    }

    fn set_power(&mut self, ctx: &Context, on: bool) {
        if let Some(power) = self.power.as_mut().filter(|power| power.on != Some(on)) {
            let level = if on { power.max } else { 0 };
            let path = format!("{}/brightness", power.path);
            self.failures.write(ctx, &path, &level.to_string());
            power.on = Some(on);
        }
    }

    fn output(&mut self, ctx: &Context, frame: Frame) {
        if self.written && frame == self.shown {
            return;
        }
        let any_lit = !frame.iter().all(|led| led.is_black());
        if any_lit {
            self.set_power(ctx, true);
        }
        let shown = self.written.then_some(&*self.shown);
        let failures = &mut self.failures;
        let whole = match &mut self.driver {
            Driver::Multicolor(nodes) => {
                write_multicolor(ctx, nodes, &frame, shown, failures);
                true
            }
            Driver::RgbNodes(leds) => {
                write_rgb_nodes(ctx, leds, &frame, shown, failures);
                true
            }
            Driver::Serial {
                about,
                color_order,
                port,
            } => {
                let bytes = encode_serial_frame(about, *color_order, &frame);
                write_serial(ctx, about, port, &bytes, failures)
            }
        };
        if !any_lit {
            self.set_power(ctx, false);
        }
        self.shown = frame;
        // A frame the UART did not take is sent whole with the next change (or the next refresh).
        self.written = whole;
    }
}

/// `shown`: what is on the LEDs, where that is known.
fn write_multicolor(
    ctx: &Context,
    nodes: &mut [Node],
    frame: &[Rgb],
    shown: Option<&[Rgb]>,
    failures: &mut Failures,
) {
    for (i, (node, led)) in nodes.iter_mut().zip(frame).enumerate() {
        if shown.is_some_and(|shown| shown[i] == *led) {
            continue;
        }
        let brightness = format!("{}/brightness", node.path);
        // Whether the node's own state must be written, or is that already.
        let turns = |on: bool| shown.is_none() || node.on != on;
        if led.is_black() {
            if turns(false) {
                failures.write(ctx, &brightness, "0");
            }
            node.on = false;
            continue;
        }
        // The kernel scales each intensity by brightness / max_brightness: brightness stays at max while lit, the
        // colour goes into the intensities (written first, so a node turned on shows the new colour at once).
        let intensity = |channel: &Option<usize>| match channel {
            Some(channel) => onto(led.0[*channel], node.max).to_string(),
            None => "0".into(),
        };
        let intensities: Vec<String> = node.index.iter().map(intensity).collect();
        let path = format!("{}/multi_intensity", node.path);
        failures.write(ctx, &path, &intensities.join(" "));
        if turns(true) {
            failures.write(ctx, &brightness, &node.max.to_string());
        }
        node.on = true;
    }
}

fn write_rgb_nodes(
    ctx: &Context,
    leds: &[[ColourNode; 3]],
    frame: &[Rgb],
    shown: Option<&[Rgb]>,
    failures: &mut Failures,
) {
    for (i, (nodes, led)) in leds.iter().zip(frame).enumerate() {
        for (channel, node) in nodes.iter().enumerate() {
            let value = led.0[channel];
            if shown.is_some_and(|shown| shown[i].0[channel] == value) {
                continue;
            }
            let path = format!("{}/brightness", node.path);
            failures.write(ctx, &path, &onto(value, node.max).to_string());
        }
    }
}

fn open_serial(ctx: &Context, about: &Serial, failures: &mut Failures) -> Option<File> {
    let port = OpenOptions::new()
        .write(true)
        .custom_flags(base::O_NOCTTY | base::O_NONBLOCK)
        .open(thimsy_base::path(&ctx.path(&about.device)));
    let port = match port {
        Ok(port) => port,
        Err(e) => {
            failures.note(ctx, &about.device, &base::strerror(base::code(&e)));
            return None;
        }
    };
    // A regular file stands in for the UART under --fake-hw: it gets the frames as they are.
    if port.is_terminal()
        && let Err(e) = raw_uart(port.as_raw_fd(), about.baud)
    {
        let what = format!("{} (termios)", about.device);
        failures.note(ctx, &what, &base::strerror(base::code(&e)));
    }
    Some(port)
}

/// False when the frame did not go out whole.
fn write_serial(
    ctx: &Context,
    about: &Serial,
    port: &mut Option<File>,
    mut bytes: &[u8],
    failures: &mut Failures,
) -> bool {
    if port.is_none() {
        *port = open_serial(ctx, about, failures);
    }
    let Some(uart) = port else { return false };
    while !bytes.is_empty() {
        let code = match uart.write(bytes) {
            Ok(n) if n > 0 => {
                bytes = &bytes[n..];
                continue;
            }
            Ok(_) => 0,
            Err(e) => base::code(&e),
        };
        // A full UART buffer (EAGAIN) drops the rest of this frame: the next change sends a whole one. The module never
        // waits on the UART.
        match code {
            EINTR => continue,
            0 => failures.note(ctx, &about.device, "short write"),
            code => failures.note(ctx, &about.device, &base::strerror(code)),
        }
        if !matches!(code, 0 | EAGAIN) {
            *port = None;
        }
        return false;
    }
    true
}

// ---- The module -----------------------------------------------------------------------------------------------------

#[derive(Default)]
struct Leds(Option<Running>);

/// Since the start, on a device with LEDs.
struct Running {
    hardware: Hardware,
    layout: Layout,
    settings: Settings,
    follow: Option<FollowColours>,
    screen_on: bool,
    /// Between the pre-suspend and the post-wake steps
    asleep: bool,
    /// sys.thimsy.padd.startselect as last seen
    start_select: bool,
    /// The effect and its speed: a change restarts the effect's cycle; any other change keeps it.
    effect: (Mode, i32),
    effect_start: Ms,
    fade: Fade,
    /// When the flash began, while it plays
    flash: Option<Ms>,
    /// What the settings show now, flash aside (a fade starts from it)
    base: Frame,
}

fn read_settings(ctx: &Context) -> Settings {
    Settings::read(|key| ctx.value(key))
}

/// Nano's Effect chooser offers an effect only while its key is "1".
fn mark_effects(ctx: &Context, layout: &Layout) {
    for effect in Effect::ALL {
        let key = effect.supported_key();
        ctx.publish(key, if effect.runs_on(layout) { "1" } else { "0" });
    }
}

impl Running {
    fn awake(&self) -> bool {
        self.screen_on && !self.asleep
    }

    /// Dark, with nothing that moves.
    fn darken(&mut self, ctx: &Context) {
        self.flash = None;
        self.fade.stop();
        ctx.cancel_timer(TICK);
        self.base = self.layout.blank();
        self.hardware.output(ctx, self.layout.blank());
    }

    fn start_flash(&mut self, ctx: &Context) {
        self.flash = Some(ctx.now());
        self.render(ctx);
        self.schedule(ctx);
    }

    /// The settings, the follow colour or the screen changed: what to show from now on.
    fn apply(&mut self, ctx: &Context, may_fade: bool) {
        if !self.awake() {
            self.darken(ctx);
            return;
        }
        let now = ctx.now();
        let effect = (self.settings.mode, self.settings.speed);
        if effect != self.effect {
            self.effect = effect;
            self.effect_start = now;
        }
        if self.settings.running_effect().is_some() {
            self.fade.stop();
        } else {
            let target = steady_frame(&self.settings, &self.layout, self.follow.as_ref());
            // The next fade starts from where this one stands now, not from the last tick's frame. Follow Screen's
            // samples can come faster than the tick (Sampling FPS over 25, or over Fade FPS), and each puts the tick
            // off: the LEDs would stay at the first frame for as long as the picture moves.
            if self.fade.started() {
                self.base = self.fade.at(now);
            }
            let length = if may_fade {
                fade_length(&self.settings)
            } else {
                0
            };
            self.fade.start(self.base.clone(), target, now, length);
        }
        self.render(ctx);
        self.schedule(ctx);
    }

    /// Writes what the LEDs show at this moment.
    fn render(&mut self, ctx: &Context) {
        let now = ctx.now();
        self.base = if !self.awake() {
            self.layout.blank()
        } else if self.settings.running_effect().is_some() {
            effect_frame(&self.settings, &self.layout, now - self.effect_start)
        } else {
            self.fade.at(now)
        };
        self.flash = self.flash.filter(|start| now - start < FLASH_TOTAL_MS);
        let frame = match self.flash {
            None => self.base.clone(),
            Some(start) if flash_on(now - start) => vec![DEFAULT_COLOUR; self.layout.total()],
            Some(_) => self.layout.blank(),
        };
        self.hardware.output(ctx, frame);
    }

    /// The next tick, only while something moves.
    fn schedule(&self, ctx: &Context) {
        let now = ctx.now();
        let effect = self.awake() && self.settings.running_effect().is_some();
        if self.flash.is_some() || effect {
            ctx.set_timer(TICK, now + TICK_MS);
        } else if self.awake() && self.fade.active(now) {
            ctx.set_timer(TICK, now + fade_step(&self.settings));
        } else {
            ctx.cancel_timer(TICK);
        }
    }

    fn key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        match key {
            KEY_START_SELECT => {
                let down = value == b"1";
                let pressed = down && !self.start_select;
                self.start_select = down;
                if pressed && self.settings.start_select_led && self.awake() {
                    self.start_flash(ctx);
                }
            }
            KEY_POWER_STATE => {
                // A wake kept dark also ends in "awake", with the screen still off.
                self.screen_on = value != b"sleeping" && !ctx.screen_kept_off();
                self.apply(ctx, false);
            }
            KEY_FOLLOW => {
                self.follow = FollowColours::parse(value);
                if self.settings.mode == Mode::Follow && self.settings.lit() {
                    self.apply(ctx, true);
                }
            }
            _ => {
                self.settings = read_settings(ctx);
                self.apply(ctx, true);
            }
        }
    }
}

impl Module for Leds {
    fn name(&self) -> &'static str {
        "Leds"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb("leds:");
        // The RGB keys one by one (not the persist.gammaos.rgb. prefix, which would also bring back the module's own
        // effect<N>.supported writes).
        for key in [
            KEY_ENABLE,
            KEY_EFFECT,
            KEY_SPEED,
            KEY_LED_BRIGHTNESS,
            KEY_MIN_LED,
            KEY_SCALE,
            KEY_SPLIT,
            KEY_COLOR_SPLIT,
            KEY_LEFT,
            KEY_RIGHT,
            KEY_FADE,
            KEY_FADE_FPS,
            KEY_FOLLOW_FPS,
            KEY_PRIMARY,
            KEY_PRIMARY_CUSTOM,
            KEY_CONTROL,
            KEY_START_SELECT_LED,
            KEY_PANEL_BRIGHTNESS,
            KEY_POWER_STATE,
            KEY_FOLLOW,
            KEY_START_SELECT,
        ] {
            wants.watch(key);
        }
        // After the backlight goes off, before the suspend; after the backlight comes back.
        wants
            .sleep_step(SleepPhase::PreSuspend, rank::BACKLIGHT, "leds-off")
            .sleep_step(SleepPhase::PostWake, rank::WAKE_BACKLIGHT, "leds-on");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        let device = match parse_led_device(&ctx.device()["leds"]) {
            Ok(device) => device,
            Err(why) => {
                ctx.log(format!("no RGB LEDs to drive: {why}"));
                return false;
            }
        };
        let layout = device.layout.clone();
        let hardware = Hardware::new(ctx, device);
        mark_effects(ctx, &layout);
        let settings = read_settings(ctx);
        ctx.log(format!(
            "{} LEDs in {} zone(s), {}",
            layout.total(),
            layout.0.len(),
            hardware.name()
        ));
        let running = self.0.insert(Running {
            hardware,
            follow: FollowColours::parse(&ctx.value(KEY_FOLLOW)),
            screen_on: ctx.value(KEY_POWER_STATE) != b"sleeping",
            asleep: false,
            start_select: ctx.is_on(KEY_START_SELECT),
            effect: (settings.mode, settings.speed),
            effect_start: ctx.now(),
            settings,
            fade: Fade::default(),
            flash: None,
            base: layout.blank(),
            layout,
        });
        running.apply(ctx, false);
        true
    }

    fn stop(&mut self, ctx: &Context) {
        if let Some(mut leds) = self.0.take() {
            leds.darken(ctx);
        }
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        let Some(leds) = &mut self.0 else {
            return refuse("not handled");
        };
        match &*request.arg {
            b"flash" => leds.start_flash(ctx),
            b"refresh" => {
                leds.settings = read_settings(ctx);
                leds.follow = FollowColours::parse(&ctx.value(KEY_FOLLOW));
                // Write every LED again.
                leds.hardware.written = false;
                leds.apply(ctx, false);
            }
            other => return refuse(format!("unknown leds request '{}'", show(other))),
        }
        ok()
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        if let Some(leds) = &mut self.0 {
            leds.key_changed(ctx, key, value);
        }
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        if let Some(leds) = &mut self.0 {
            leds.render(ctx);
            leds.schedule(ctx);
        }
    }

    fn on_sleep_step(&mut self, ctx: &Context, phase: SleepPhase, _id: &str) {
        let Some(leds) = &mut self.0 else { return };
        if phase == SleepPhase::PreSuspend {
            leds.asleep = true;
            // A few sysfs writes or one UART frame: well under a second.
            leds.darken(ctx);
            return;
        }
        // The wake: the screen is coming back (sys.thimsy.power.state turns "awake" after this step, and the module
        // would not hear of it as a change: the value it last saw is "awake"). Not when PlugWake keeps this wake dark
        // (a charger pulled or put back): the device sleeps again, and the next wake step or "awake" with the screen
        // lit turns the LEDs on.
        leds.asleep = false;
        leds.screen_on = !ctx.screen_kept_off();
        leds.hardware.written = false;
        leds.apply(ctx, false);
    }
}
