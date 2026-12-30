// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The panel, through the framebuffer that the kernel's own driver has.

use std::fs::{File, OpenOptions};
use std::io::Write;
use std::os::unix::fs::FileExt;
use std::time::{Duration, Instant};

use thimsy_base::number;
use thimsy_update::starter::Say;
use thimsy_update::text::read_small;

use crate::picture::{Frame, Pack, View, paint};
use crate::{kernel, locale, log, names_in};

const WAIT: Duration = Duration::from_secs(5);
/// Of 255.
const BACKLIGHT: i32 = 128;

/// The texts' keys (kStartTexts).
const fn key_of(what: Say) -> &'static str {
    match what {
        Say::Checking => "check",
        Say::Installing => "install",
        Say::Verifying => "verify",
        Say::PuttingBack => "back",
        Say::LowBattery => "battery",
        Say::CardBad => "card",
        Say::OtherCard => "other",
        Say::NeedFile => "file",
    }
}

struct Panel {
    file: File,
    frame: Frame,
    pack: Option<Pack>,
    /// Bytes from one row to the next, and where the first pixel is.
    line: u64,
    origin: u64,
}

pub struct Screen {
    panel: Option<Panel>,
    language: String,
    shown: Option<View>,
}

fn read_pack(name: &str) -> Option<Pack> {
    let path = format!("/pictures/{name}");
    let size = std::fs::metadata(&path).ok()?.len();
    let small = size <= Pack::MOST_BYTES as u64;
    small
        .then(|| std::fs::read(path).ok())
        .flatten()
        .and_then(Pack::parse)
}

impl Panel {
    fn open(turn: i32) -> Result<Self, &'static str> {
        let until = Instant::now() + WAIT;
        let file = loop {
            match OpenOptions::new().read(true).write(true).open("/dev/fb0") {
                Ok(file) => break file,
                Err(_) if Instant::now() < until => std::thread::sleep(Duration::from_millis(20)),
                Err(_) => return Err("no screen"),
            }
        };
        const OTHER: &str = "the screen has other pixels than this program writes";
        let (var, fix) = kernel::screen_info(&file).map_err(|_| OTHER)?;
        let offsets = [var.red, var.green, var.blue].map(|bits| bits.offset);
        let sizes = 1..=1 << 14;
        if var.bits_per_pixel != 32
            || offsets != [16, 8, 0]
            || !sizes.contains(&var.width)
            || !sizes.contains(&var.height)
            || fix.line_length < var.width * 4
        {
            return Err(OTHER);
        }
        let frame = Frame::new(var.width as i32, var.height as i32, turn);
        let (width, height) = frame.picture_size();
        let line = u64::from(fix.line_length);
        Ok(Self {
            pack: read_pack(&format!("{width}x{height}.pack")).or_else(|| {
                log(&format!("no picture for {width}x{height}"));
                names_in("/pictures")
                    .iter()
                    .find_map(|name| read_pack(name))
            }),
            origin: u64::from(var.y_offset) * line + u64::from(var.x_offset) * 4,
            line,
            frame,
            file,
        })
    }

    fn show(&mut self, language: &str, view: &View) {
        paint(self.pack.as_ref(), &mut self.frame, language, view);
        let rows = self.frame.rows().zip(0u64..);
        for (row, y) in rows {
            if self
                .file
                .write_all_at(row, self.origin + y * self.line)
                .is_err()
            {
                break;
            }
        }
    }
}

/// Every backlight there is, as nano/NanoBacklight.h has them: a level of 255, by the most that each of them has.
fn light_up() {
    let lights = names_in("/sys/class/backlight").into_iter();
    let lights = lights.map(|name| format!("/sys/class/backlight/{name}"));
    for light in lights.chain(["/sys/class/leds/lcd-backlight".into()]) {
        let most = number::int(&read_small(format!("{light}/max_brightness").as_bytes()));
        let most = if most > 0 { i64::from(most) } else { 255 };
        let level = (i64::from(BACKLIGHT) * most / 255).max(1);
        let file = OpenOptions::new()
            .write(true)
            .open(format!("{light}/brightness"));
        if let Ok(mut file) = file {
            let _ = file.write_all(level.to_string().as_bytes());
        }
    }
}

impl Screen {
    /// `turn`: the panel's, 0, 90, 180 or 270.
    pub fn open(turn: i32) -> Self {
        Self {
            panel: Panel::open(turn).map_err(log).ok(),
            language: "en".into(),
            shown: None,
        }
    }

    pub fn set_language(&mut self, locale: &[u8]) {
        self.language = locale::code_for(locale);
    }

    /// `percent` only counts for a step.
    pub fn show(&mut self, what: Say, percent: u32, file: &str) {
        use Say::{Checking, Installing, PuttingBack, Verifying};
        let step = matches!(what, Checking | Installing | Verifying | PuttingBack);
        let view = View {
            text: key_of(what),
            percent: step.then_some(percent),
            file: file.into(),
        };
        if self.shown.as_ref() == Some(&view) {
            return;
        }
        let first = self.shown.is_none();
        if self
            .shown
            .as_ref()
            .is_none_or(|shown| shown.text != view.text)
        {
            let percent = view.percent.map_or(-1, i64::from);
            log(&format!("{}/{percent}/{file}", view.text));
        }
        if let Some(panel) = &mut self.panel {
            panel.show(&self.language, &view);
            if first {
                kernel::unblank(&panel.file);
                light_up();
            }
        }
        self.shown = Some(view);
    }
}
