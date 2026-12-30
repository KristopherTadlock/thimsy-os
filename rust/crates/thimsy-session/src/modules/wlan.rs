// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Wlan: a USB Wi-Fi stick's driver, Wi-Fi on the interface that is there, and whether the device has Wi-Fi at all.
//!
//! The driver: nothing in the image loads a module for a device that is plugged in, so this module does it for USB
//! Wi-Fi sticks and for nothing else (core/usb_wifi.rs: a fixed list of drivers, found by the kernel's modules.alias).
//! At the start, once the uevents are open, it looks at the USB interfaces that have no driver yet; from then on at
//! each one that is plugged in.
//!
//! Wi-Fi itself: when a wlan interface comes or goes and Wi-Fi is on, it asks for "wifi:follow" (the Radios module:
//! D30net follow) [`FOLLOW`] later, so a stick that drops off the bus and comes back asks once. That starts Wi-Fi on a
//! stick just plugged in and stops it when the stick is pulled. During the boot D30net's own start does this, so what
//! comes before rcD has finished is asked for when it has.
//!
//! And the key, for Nano's menus (sys.thimsy.net.wifi, which Cap::Wifi reads): "1" with Wi-Fi, "0" without. Nano hides
//! its Wi-Fi rows only on "0", so the key stays unset until this module is sure. Found at run time, never from the
//! device's model: a USB Wi-Fi stick counts.
//!
//!   - At the start: a wlan interface, or a chip on the SDIO bus (handhelds' built-in Wi-Fi; a memory card is never on
//!     it), is Wi-Fi, also while its driver loads or after it failed. With neither, the module looks again after
//!     [`SETTLE`], twice as long as D30net waits for wlan0, and says "0" only then. While the drivers that load after
//!     the menu are still to come (core/late_drivers.rs) it says nothing and looks again: one of them gives a built-in
//!     chip its power.
//!   - A wlan interface that appears later (a stick, a slow driver) is "1" at once.
//!   - One that goes makes the key "0" again only where the first look found none, after [`SETTLE`] (a stick is off the
//!     bus for a moment on a wake). A device that had Wi-Fi at the start keeps "1" when the interface goes: its driver
//!     crashed.
//!
//! Wi-Fi turned off (D30net stop) keeps the interface, so it keeps "1".

use thimsy_base::boot_marks::DEFERRED_DONE_KEY;
use thimsy_base::show;
use thimsy_base::uevent::Uevent;

use super::radios::{TOOLS_LOG, WIFI_SWITCH_KEY};
use crate::core::Ms;
use crate::core::late_drivers::late_drivers_pending;
use crate::core::module::{Context, Declarations, Module, SpawnSpec};
use crate::core::usb_wifi::{self, Alias};
use crate::io::proc::exit_code;
use crate::io::sysfs::text;

pub const WIFI_KEY: &str = "sys.thimsy.net.wifi";
pub const SETTLE: Ms = 10_000;
pub const FOLLOW: Ms = 500;

const LOOK: i32 = 1;
const SCAN: i32 = 2;
const FOLLOW_NOW: i32 = 3;

pub fn make() -> Box<dyn Module> {
    Box::new(Wlan::default())
}

#[derive(Default)]
struct Wlan {
    /// A look found no Wi-Fi: what appears after it was plugged in.
    none: bool,
    /// An interface came or went before the boot's scripts had finished.
    waiting: bool,
    /// Of the running kernel, once they are needed: its modules do not change while it runs.
    aliases: Option<Vec<Alias>>,
}

/// D30net's own test for the interface it starts: /sys/class/net/wlan*.
fn has_interface(ctx: &Context) -> bool {
    let names = ctx.sysfs().list("/sys/class/net");
    names.iter().any(|name| name.starts_with(b"wlan"))
}

fn has_wifi(ctx: &Context) -> bool {
    has_interface(ctx) || !ctx.sysfs().list("/sys/bus/sdio/devices").is_empty()
}

/// rcD has finished, D30net with it.
fn booted(ctx: &Context) -> bool {
    ctx.is_on(DEFERRED_DONE_KEY)
}

fn publish(ctx: &Context, on: bool) {
    let value: &[u8] = if on { b"1" } else { b"0" };
    if ctx.value(WIFI_KEY) != value {
        ctx.set(WIFI_KEY, value);
        ctx.log(if on {
            "Wi-Fi is there"
        } else {
            "no Wi-Fi on this device"
        });
    }
}

fn read_aliases(ctx: &Context) -> Option<Vec<Alias>> {
    let release = ctx.sysfs().read_line("/proc/sys/kernel/osrelease")?;
    let file = text([b"/lib/modules/", &release, b"/modules.alias"]);
    Some(usb_wifi::parse_aliases(&ctx.sysfs().read_all(file)?))
}

impl Wlan {
    fn follow(&mut self, ctx: &Context) {
        self.waiting = !booted(ctx);
        if !self.waiting && ctx.is_on(WIFI_SWITCH_KEY) {
            ctx.request("wifi:follow");
        }
    }

    /// The USB interfaces that are there and have no driver.
    fn scan(&mut self, ctx: &Context) {
        const DIR: &[u8] = b"/sys/bus/usb/devices/";
        for name in ctx.sysfs().list(DIR) {
            if !ctx.sysfs().exists(text([DIR, &name, b"/driver"]))
                && let Some(modalias) = ctx.sysfs().read_line(text([DIR, &name, b"/modalias"]))
            {
                self.load_driver(ctx, &modalias);
            }
        }
    }

    fn load_driver(&mut self, ctx: &Context, modalias: &[u8]) {
        if !usb_wifi::is_usb_modalias(modalias) {
            return;
        }
        let aliases = self
            .aliases
            .get_or_insert_with(|| read_aliases(ctx).unwrap_or_default());
        for module in usb_wifi::drivers_for(aliases, modalias) {
            if ctx.sysfs().exists(format!("/sys/module/{module}")) {
                continue; // the kernel binds it itself
            }
            ctx.log(format!(
                "a USB Wi-Fi stick ({}): loading {module}",
                show(modalias)
            ));
            let spec = SpawnSpec {
                log_file: ctx.path(TOOLS_LOG),
                ..SpawnSpec::new([ctx.tool("modprobe"), module.into()])
            };
            ctx.spawn_then::<Self>(spec, move |_, ctx, _, status| {
                let code = exit_code(status);
                if code != 0 {
                    ctx.log(format!("modprobe {module} failed ({code})"));
                }
            });
        }
    }
}

impl Module for Wlan {
    fn name(&self) -> &'static str {
        "Wlan"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.uevents("net").uevents("usb").watch(DEFERRED_DONE_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        if has_wifi(ctx) {
            publish(ctx, true);
        } else {
            ctx.set_timer_in(LOOK, SETTLE);
        }
        // The session opens its uevents after the modules start: a look from its loop misses nothing.
        ctx.set_timer_in(SCAN, 0);
        true
    }

    fn stop(&mut self, ctx: &Context) {
        for timer in [LOOK, SCAN, FOLLOW_NOW] {
            ctx.cancel_timer(timer);
        }
    }

    fn on_uevent(&mut self, ctx: &Context, event: &Uevent) {
        let action = &event.action[..];
        if event.get("SUBSYSTEM") == b"usb" {
            if action == b"add" && event.get("DEVTYPE") == b"usb_interface" {
                self.load_driver(ctx, event.get("MODALIAS"));
            }
            return;
        }
        let came_or_went = action == b"add" || action == b"remove";
        if came_or_went && event.get("INTERFACE").starts_with(b"wlan") {
            ctx.set_timer_in(FOLLOW_NOW, FOLLOW);
        }
        if action == b"remove" {
            // Looked at once it has settled. The first look may still be waiting: it is moved.
            if (self.none || ctx.timer_set(LOOK)) && !has_interface(ctx) {
                ctx.set_timer_in(LOOK, SETTLE);
            }
        } else if has_interface(ctx) {
            // Else lo, a USB network, a wired adapter.
            ctx.cancel_timer(LOOK);
            publish(ctx, true);
        }
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, _value: &[u8]) {
        if self.waiting {
            self.follow(ctx);
        }
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        match id {
            SCAN => {
                self.scan(ctx);
                // A session started again after the boot: an interface may have come or gone meanwhile.
                if booted(ctx) {
                    self.follow(ctx);
                }
            }
            FOLLOW_NOW => self.follow(ctx),
            LOOK => {
                let on = has_wifi(ctx);
                if !on && late_drivers_pending(ctx.sysfs()) {
                    // The built-in chip's slot has no power yet: a long time before the menu (a first start, the
                    // charger's screen) is no answer.
                    ctx.set_timer_in(LOOK, SETTLE);
                    return;
                }
                self.none |= !on;
                publish(ctx, on);
            }
            _ => {}
        }
    }
}
